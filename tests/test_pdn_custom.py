import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import signal
import ssl
import subprocess
import tarfile
import tempfile
import threading
import unittest

from test_pdn import BINARY, PROJECT
from test_pdn_events import assert_events
from test_pdn_install import DEPS, make_archive


BUSYBOX = PROJECT / "android/proot-engine/src/main/jniLibs/arm64-v8a/libbusybox.so"
CA_PATH = "etc/ssl/certs/ca-certificates.crt"
FILES = [("bin/tool", "file", b"guest\n")]
CUSTOM = ("install", "custom", "--as", "guest")


def make_certificate(directory):
    ndk = Path(os.environ["NDK_PATH"])
    toolchain, = ndk.glob("toolchains/llvm/prebuilt/*")
    resource, = (toolchain / "lib/clang").iterdir()
    compiler = os.environ.get("CC", "clang")
    flags = ["--target=aarch64-linux-android24", f"--sysroot={toolchain / 'sysroot'}",
             f"-resource-dir={resource}", "-D_GNU_SOURCE"]
    if "-fno-termux-rpath" in subprocess.check_output([compiler, "--help"], text=True):
        flags.append("-fno-termux-rpath")

    # Add a DER subjectAltName containing the IPv4 loopback address to the localhost fixture.
    source = directory / "cert.c"
    template = (PROJECT / "tests/pdn_test_cert.c").read_text()
    source.write_text(template.replace("    if (mbedtls_x509write_crt_set_subject_name", r'''
    const unsigned char san[] = {0x30, 6, 0x87, 4, 127, 0, 0, 1};
    if (mbedtls_x509write_crt_set_extension(&cert, "\x55\x1d\x11", 3, 0, san, sizeof(san)) != 0)
        goto done;
    if (mbedtls_x509write_crt_set_subject_name'''))
    generator = directory / "certgen"
    key, cert = directory / "key.pem", directory / "cert.pem"
    subprocess.run([compiler, *flags, source, f"-I{DEPS / 'include'}", f"-L{DEPS / 'lib'}",
                    "-lmbedtls", "-lmbedx509", "-lmbedcrypto", "-o", generator], check=True)
    subprocess.run([generator, key, cert], check=True)
    return cert, key


class CustomTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shared = tempfile.TemporaryDirectory(prefix="pdn-custom-fixtures-", dir=PROJECT / "build")
        cls.addClassCleanup(shared.cleanup)
        directory = Path(shared.name)
        cls.cert, key = make_certificate(directory)
        cls.archive = directory / "guest.tar.gz"
        make_archive(cls.archive, FILES)
        cls.payload = cls.archive.read_bytes()
        cls.digest = hashlib.sha256(cls.payload).hexdigest()
        cls.started = threading.Event()
        cls.release = threading.Event()

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                path = self.path.partition("?")[0]
                if path == "/redirect":
                    self.send_response(302)
                    self.send_header("Location", "/guest")
                    self.end_headers()
                    return
                if path not in ("/guest", "/slow"):
                    self.send_error(404)
                    return
                self.send_response(200)
                self.send_header("Content-Length", str(len(cls.payload)))
                self.end_headers()
                if path == "/slow":
                    self.wfile.write(cls.payload[:32])
                    cls.started.set()
                    cls.release.wait(15)
                else:
                    self.wfile.write(cls.payload)

        def serve(scheme):
            server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
            cls.addClassCleanup(server.server_close)
            if scheme == "https":
                context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                context.load_cert_chain(cls.cert, key)
                server.socket = context.wrap_socket(server.socket, server_side=True)
            thread = threading.Thread(target=server.serve_forever, args=(0.02,), daemon=True)
            thread.start()
            cls.addClassCleanup(thread.join)
            cls.addClassCleanup(server.shutdown)
            return f"{scheme}://127.0.0.1:{server.server_port}"

        cls.http = serve("http")
        cls.https = serve("https")

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="pdn-custom-", dir=PROJECT / "build")
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.roots = self.base / "roots"
        self.root = self.roots / "guest"
        self.env = {"PATH": "/system/bin", "PDN_ROOTFS_DIR": str(self.roots),
                    "PDN_CA_BUNDLE": str(self.cert)}
        if "LLVM_PROFILE_FILE" in os.environ:
            self.env["LLVM_PROFILE_FILE"] = os.environ["LLVM_PROFILE_FILE"]

    def good(self, *args):
        result = subprocess.run([BINARY, *args], env=self.env, capture_output=True,
                                text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def install(self, *args, data=None, error=None, status=1):
        path = self.base / "events.jsonl"
        path.write_bytes(b"")
        path.chmod(0o600)
        env = dict(self.env, PDN_EVENT_FILE=str(path), PDN_OPERATION_ID="custom-test")
        result = subprocess.run([BINARY, *args], env=env, capture_output=True,
                                input=data, timeout=20)
        self.assertEqual(result.returncode, status if error else 0, result.stderr)
        events = assert_events(self, path, "install", "custom-test", result.returncode,
                               "manager_error" if error else "success")
        if error:
            self.assertEqual([e["code"] for e in events if e["type"] == "error"], [error], events)
            self.assertEqual(events[-1]["code"], error)
        return events

    def assert_clean(self):
        self.assertEqual([p.name for p in self.roots.glob("*") if p.name != ".pdn-install.lock"], [])

    def assert_metadata(self, digest, name="guest"):
        raw = (self.roots / name / ".pdn-instance").read_text()
        listing = self.good("list", "--json")
        row, = [r for r in json.loads(listing)["distributions"] if r["name"] == name]
        disk = dict(line.split("=", 1) for line in raw.splitlines())
        for record in (disk, row["instance"]):
            self.assertEqual(record["distro"], "custom")
            self.assertEqual(record["sha256"], digest)
            self.assertEqual(record["name"], name)
        self.assertEqual(disk["source_url"], "")
        self.assertIsNone(row["instance"]["source_url"])
        self.assertNotRegex(raw + listing, r"https?://|private-token")

    def test_invalid_options(self):
        local = ("--archive", self.archive)
        remote = ("--url", self.http + "/guest")
        cases = [
            ("install", "custom", *local), CUSTOM, (*CUSTOM, *local, *remote),
            (*CUSTOM, *remote, "--mirror", "official"),
            ("install", "alpine", *remote),
            ("install", "alpine", *local, "--sha256", self.digest),
        ]
        for args in cases:
            with self.subTest(args=args):
                self.install(*args, error="invalid_argument", status=2)
                self.assert_clean()

    def test_invalid_urls(self):
        for url in ("file:///tmp/root", "ftp://127.0.0.1/root", "", "http://",
                    self.http + "/a\nb", self.http + "/a\tb", self.http + "/\x7f"):
            with self.subTest(url=url):
                self.install(*CUSTOM, "--url", url, error="invalid_argument", status=2)
                self.assert_clean()

    def test_invalid_sha256(self):
        for digest in ("a" * 63, "a" * 65, "g" * 64):
            with self.subTest(digest=digest):
                self.install(*CUSTOM, "--archive", self.archive, "--sha256", digest,
                             error="invalid_argument", status=2)
                self.assert_clean()

    def test_invalid_alias(self):
        self.install("install", "custom", "--as", "../bad", "--archive", self.archive,
                     error="name_invalid")
        self.assert_clean()

    def test_duplicate_instance(self):
        self.install(*CUSTOM, "--archive", self.archive)
        before = (self.root / ".pdn-instance").read_bytes()
        self.install(*CUSTOM, "--archive", self.archive, error="rootfs_exists")
        self.assertEqual((self.root / ".pdn-instance").read_bytes(), before)

    def test_local_formats(self):
        for name, suffix, mode in (("raw", ".tar", "w"), ("gzip", ".tar.gz", "w:gz"),
                                   ("xz", ".tar.xz", "w:xz")):
            with self.subTest(suffix=suffix):
                path = self.base / ("guest" + suffix)
                with tarfile.open(path, mode) as archive:
                    item = tarfile.TarInfo("bin/tool")
                    item.size = len(b"guest\n")
                    archive.addfile(item, io.BytesIO(b"guest\n"))
                self.install("install", "custom", "--as", name, "--archive", path)
                self.assertEqual((self.roots / name / "bin/tool").read_bytes(), b"guest\n")
                self.assert_metadata(hashlib.sha256(path.read_bytes()).hexdigest(), name)

    def test_stdin_lowercase_checksum(self):
        self.install(*CUSTOM, "--archive", "-", "--sha256", self.digest, data=self.payload)
        self.assertEqual((self.root / "bin/tool").read_bytes(), b"guest\n")
        self.assert_metadata(self.digest)

    def test_redirect_uppercase_checksum_and_events(self):
        events = self.install(*CUSTOM, "--url", self.http + "/redirect?private-token",
                              "--sha256", self.digest.upper())
        stages = [e["stage"] for e in events if e["type"] == "stage"]
        expected = ["downloading", "verifying", "extracting", "configuring", "publishing"]
        self.assertEqual([s for s in stages if s in expected], expected)
        self.assertIn("progress", [e["type"] for e in events])
        self.assert_metadata(self.digest)
        self.assertEqual(json.loads(self.good("cache", "list", "--json"))["entries"], [])

    def test_https_and_network_defaults(self):
        self.install(*CUSTOM, "--url", self.https + "/guest?private-token")
        self.assert_metadata(self.digest)
        self.assertIn("nameserver ", (self.root / "etc/resolv.conf").read_text())
        self.assertEqual((self.root / CA_PATH).read_bytes().strip(), self.cert.read_bytes().strip())

    def test_http_not_found(self):
        self.install(*CUSTOM, "--url", self.http + "/missing", error="http_error")
        self.assert_clean()

    def test_checksum_mismatch(self):
        self.install(*CUSTOM, "--url", self.http + "/guest", "--sha256", "0" * 64,
                     error="archive_checksum_mismatch")
        self.assert_clean()

    def test_unsafe_entries(self):
        outside = self.base / "escape"
        for entry in (("../escape", "file", b"x"), (str(outside), "file", b"x"),
                      ("bin/alias/", "hardlink", "bin/tool"), ("bin/alias", "hardlink", "bin/tool/")):
            with self.subTest(entry=entry):
                path = self.base / "unsafe.tar.gz"
                make_archive(path, FILES + [entry])
                self.install(*CUSTOM, "--archive", path, error="archive_unsafe")
                self.assertFalse(outside.exists())
                self.assert_clean()

    def test_preserve_network_and_repositories(self):
        files = ["etc/resolv.conf", CA_PATH, "etc/apk/repositories", "etc/apt/sources.list",
                 "etc/apt/sources.list.d/ubuntu.sources", "etc/pacman.d/mirrorlist"]
        entries = [(name, "file", f"original {name}\n".encode()) for name in files]
        path = self.base / "configured.tar.gz"
        make_archive(path, FILES + entries)
        self.install(*CUSTOM, "--archive", path)
        for name, _, data in entries:
            self.assertEqual((self.root / name).read_bytes(), data)

    def test_sigkill_download_recovery(self):
        with subprocess.Popen([BINARY, *CUSTOM, "--url", self.http + "/slow"], env=self.env,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
            try:
                self.assertTrue(self.started.wait(10), "download did not start")
                process.kill()
                self.assertEqual(process.wait(timeout=5), -signal.SIGKILL)
            finally:
                self.release.set()
                if process.poll() is None:
                    process.kill()
        entry, = json.loads(self.good("recovery", "list", "--json"))["entries"]
        self.assertEqual(entry["target"], "guest")
        self.assertEqual(entry["phase"], "downloading")
        self.assertEqual(entry["status"], "interrupted")
        self.good("recovery", "clear", entry["id"], "--yes")
        self.assertEqual(json.loads(self.good("recovery", "list", "--json"))["entries"], [])
        self.assert_clean()

    def test_runnable_lifecycle(self):
        path = self.base / "busybox.tar.gz"
        make_archive(path, [("bin", "dir", ""), ("root", "dir", ""), ("tmp", "dir", ""),
                            ("bin/busybox", "file", BUSYBOX.read_bytes()), ("bin/sh", "link", "busybox")])
        self.install(*CUSTOM, "--archive", path)
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        self.assert_metadata(digest)
        self.assertEqual(self.good("exec", "guest", "--", "/bin/sh", "-c", "echo ok"), "ok\n")
        self.good("config", "guest", "--show")
        backup = self.base / "backup.tar.gz"
        self.good("backup", "guest", backup)
        self.good("restore", "saved", backup)
        self.good("clone", "saved", "copy")
        self.good("rename", "copy", "renamed")
        self.assertFalse((self.roots / "copy").exists())
        self.assert_metadata(digest, "renamed")
        self.assertEqual(self.good("exec", "renamed", "--", "/bin/sh", "-c", "echo ok"), "ok\n")
        for name in ("guest", "saved", "renamed"):
            self.good("remove", name, "--yes")
        self.assertEqual(json.loads(self.good("list", "--json"))["distributions"], [])


if __name__ == "__main__":
    unittest.main()
