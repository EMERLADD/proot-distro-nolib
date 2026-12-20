import base64
import hashlib
import http.server
import io
import json
from pathlib import Path
import signal
import ssl
import subprocess
import tarfile
import tempfile
import threading
import time
import unittest
from urllib.parse import parse_qs, urlsplit

from test_pdn import BINARY, PROJECT
from test_pdn_custom import BUSYBOX, CA_PATH, make_certificate
from test_pdn_events import assert_events


def digest(data):
    return hashlib.sha256(data).hexdigest()


def encode(value):
    return json.dumps(value).encode()


def tar(files, compression=""):
    output = io.BytesIO()
    with tarfile.open(fileobj=output, mode="w:" + compression) as archive:
        for name, data in files.items():
            info = tarfile.TarInfo(name)
            info.mode = 0o755
            if data is None:
                info.type = tarfile.DIRTYPE
            elif isinstance(data, tuple):
                info.type, info.linkname = data
            else:
                info.size = len(data)
            archive.addfile(info, io.BytesIO(data) if info.size else None)
    return output.getvalue()


# zstd -qc on tar({"value": b"zstd"}), usable without a host zstd encoder.
ZSTD_LAYER = base64.b64decode(
    b"KLUv/QRYPQIAxAJ2YWx1ZQAwMDAwNzU1MDAwMDAwNAAAMDA3MDAxACAwAHVzdGFyADB6c3RkAAkA"
    b"+AXwCgEqiDekBoDkQAQwaIBj5TI7gSIvbTUz"
)


def docker(first, second):
    path = "blobs/sha256/" + digest(second)
    return {"manifest.json": encode([{"Layers": ["a/layer.tar", path]}, {}]),
            "a/layer.tar": first, path: second}


def layout(*layers, media="application/vnd.oci.image.layer.v1.tar"):
    files = {"oci-layout": b'{"imageLayoutVersion":"1.0.0"}'}

    def blob(data):
        files["blobs/sha256/" + digest(data)] = data
        return {"digest": "sha256:" + digest(data)}

    manifest = blob(encode({"layers": [dict(blob(data), mediaType=media) for data in layers]}))
    platform = {"os": "linux", "architecture": "arm64", "variant": "v8"}
    index = {"manifests": [{"platform": dict(platform, architecture="amd64")},
                           {"platform": dict(platform, variant="v9")},
                           dict(manifest, platform=platform)]}
    for _ in range(2):
        index = {"manifests": [blob(encode(index))]}
    files["index.json"] = encode(index)
    return files


IMAGE = "team/demo"
PREFIX = "/v2/" + IMAGE + "/"
TOKEN = "private-oci-test-token"
LAYER = "application/vnd.oci.image.layer.v1.tar"
MANIFEST = "application/vnd.oci.image.manifest.v1+json"
INDEX = "application/vnd.oci.image.index.v1+json"


def descriptor(data, media):
    return {"digest": "sha256:" + digest(data), "mediaType": media, "size": len(data)}


def index(*entries):
    return encode(dict(schemaVersion=2, mediaType=INDEX, manifests=entries))


class Registry:
    def __init__(self, case, layers, *, auth=False, tls=False):
        self.expected = "Bearer " + TOKEN
        self.challenge = None
        self.requests = []
        self.cdn_requests = []
        self.queries = []
        self.started = threading.Event()
        self.release = threading.Event()
        self.slow = False
        self.blobs = {}
        entries = []
        for data, media in layers:
            entry = descriptor(data, media)
            entries.append(entry)
            self.blobs[PREFIX + "blobs/" + entry["digest"]] = data
        self.manifest = encode(dict(schemaVersion=2, mediaType=MANIFEST, layers=entries))
        self.pin = "sha256:" + digest(self.manifest)
        self.manifests = {"latest": self.manifest, self.pin: self.manifest}

        self.cdn = self.serve(case, self.storage) if auth else None
        self.url = self.serve(case, self.registry, tls)
        case.addCleanup(self.release.set)

    @staticmethod
    def serve(case, callback, tls=False):
        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):
                callback(self)

            def reply(self, data=b"", status=200, headers=None):
                self.send_response(status)
                for name, value in (headers or {}).items():
                    self.send_header(name, value)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

        server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        case.addCleanup(server.server_close)
        if tls:
            cert, key = make_certificate(case.base)
            case.env["PDN_CA_BUNDLE"] = str(cert)
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(cert, key)
            server.socket = context.wrap_socket(server.socket, server_side=True)
        thread = threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True)
        thread.start()
        case.addCleanup(thread.join)
        case.addCleanup(server.shutdown)
        scheme = "https" if tls else "http"
        return f"{scheme}://127.0.0.1:{server.server_port}"

    def storage(self, request):
        self.cdn_requests.append((request.path, request.headers.get("Authorization")))
        request.reply(self.blobs[request.path])

    def registry(self, request):
        path = request.path
        authorization = request.headers.get("Authorization")
        self.requests.append((path, authorization))
        if path.startswith("/token?"):
            self.queries.append(parse_qs(urlsplit(path).query))
            return request.reply(encode({"token": TOKEN}))
        if self.cdn and authorization != self.expected:
            challenge = self.challenge or (f'Bearer realm="{self.url}/token",service="registry",'
                         f'scope="repository:{IMAGE}:pull"')
            return request.reply(status=401, headers={"WWW-Authenticate": challenge})
        if path in self.blobs:
            if self.cdn:
                return request.reply(status=302, headers={"Location": self.cdn + path})
            data = self.blobs[path]
            if self.slow:
                request.send_response(200)
                request.send_header("Content-Length", str(len(data)))
                request.end_headers()
                request.wfile.write(data[:8192])
                self.started.set()
                self.release.wait(15)
                return
            return request.reply(data)
        if path.startswith(PREFIX + "manifests/"):
            ref = path.rsplit("/", 1)[1]
            if ref in self.manifests:
                return request.reply(self.manifests[ref])
        request.reply(status=404)

    def args(self, suffix=""):
        return ("install", "oci", "--as", "guest", "--image", IMAGE + suffix, "--mirror", self.url)


class OciTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=PROJECT / "build")
        self.addCleanup(temp.cleanup)
        self.base = Path(temp.name)
        self.roots = self.base / "roots"
        self.root = self.roots / "guest"
        self.env = {"PDN_ROOTFS_DIR": str(self.roots), "PATH": "/system/bin"}

    def cli(self, *args, data=None, error=None):
        result = subprocess.run([BINARY, *args], env=self.env, input=data,
                                capture_output=True, timeout=30)
        self.stderr = result.stderr
        if error is not None:
            self.assertNotEqual(result.returncode, 0, args)
            self.assertIn(error, result.stderr.decode())
            self.assertFalse(self.root.exists())
            self.assertFalse([p for p in self.roots.glob("*") if p.name != ".pdn-install.lock"])
        else:
            self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def install(self, payload, error=None):
        self.cli("install", "OcI", "--as", "guest", "--archive", "-", data=payload, error=error)

    def test_lifecycle(self):
        lower = tar({"bin/busybox": BUSYBOX.read_bytes(), "bin/sh": (tarfile.SYMTYPE, "busybox"),
                     "root": None, "tmp": None, "gone": b"a", "tree/a/b": b"b",
                     "opaque/lower": b"", "replace/file": b"", "link": (tarfile.SYMTYPE, "/"),
                     "etc/resolv.conf": b"dns", CA_PATH: b"cert", "etc/apk/repositories": b"repo"}, "gz")
        upper = tar({".wh.gone": b"", ".wh.tree": b"", "opaque/new": b"new",
                     "opaque/.wh..wh..opq": b"", "replace": b"file", "link": None,
                     "link/new": b"ok"}, "xz")
        payload = tar(layout(lower, upper))
        archive = self.base / "image.tar"
        archive.write_bytes(payload)
        self.cli("install", "oci", "--archive", archive, "--as", "guest")
        for name in ("gone", "tree", "opaque/lower"):
            self.assertFalse((self.root / name).exists())
        self.assertFalse(list(self.root.rglob(".wh.*")))
        for name, expected in {"opaque/new": b"new", "replace": b"file", "link/new": b"ok",
                               "etc/resolv.conf": b"dns", CA_PATH: b"cert",
                               "etc/apk/repositories": b"repo"}.items():
            self.assertEqual((self.root / name).read_bytes(), expected)
        disk = dict(line.split("=", 1) for line in (self.root / ".pdn-instance").read_text().splitlines())
        row, = json.loads(self.cli("list", "--json"))["distributions"]
        for record in (disk, row["instance"]):
            for key, expected in dict(distro="oci", distro_version="unknown", architecture="aarch64",
                                      source="archive", sha256=digest(payload)).items():
                self.assertEqual(record[key], expected)
        self.assertEqual(disk["source_url"], "")
        self.assertIsNone(row["instance"]["source_url"])
        self.assertEqual(self.cli("exec", "guest", "--", "/bin/sh", "-c", "echo ok"), b"ok\n")
        self.cli("remove", "guest", "--yes")
        self.assertFalse(self.root.exists())

    def test_docker_stdin(self):
        files = docker(tar({"value": b"first"}), tar({"value": b"second"}))
        files["manifest.json"] = files["manifest.json"].replace(b'a/layer', b'\\u0061\\/layer')
        for compression in ("gz", "xz"):
            self.install(tar(files, compression))
            self.assertEqual((self.root / "value").read_bytes(), b"second")
            for name in (CA_PATH, "etc/resolv.conf"):
                self.assertTrue((self.root / name).stat().st_size)
            self.cli("remove", "guest", "--yes")

    def test_json_and_cumulative_limit(self):
        files = docker(tar({"old": b"x"}), tar({"new": b"y"}))
        manifest = json.loads(files["manifest.json"])
        manifest[0]["extra"] = [True, False, None, -1.2e-10, '"\\/\b\f\n\r\t\u0000😀']
        files["manifest.json"] = encode(manifest)
        self.install(tar(files))
        self.cli("remove", "guest", "--yes")
        manifest[0]["Layers"][0] += "\u0000ignored"
        files["manifest.json"] = encode(manifest)
        self.install(tar(files), "unsafe Docker layer path")
        # The second header alone fits the byte limit. Its data must never be read.
        huge = tarfile.TarInfo("huge")
        huge.size = 4 << 30
        self.install(tar(layout(tar({"small": b"x"}), huge.tobuf())), "extraction limits")

    def test_zstd_layer(self):
        self.install(tar(layout(ZSTD_LAYER, media=LAYER + "+zstd")))
        self.assertEqual((self.root / "value").read_bytes(), b"zstd")

    def test_rejections(self):
        layer = tar({"file": b"one"})
        for files in (layout(layer), docker(layer, layer)):
            for name in list(files):
                if name.startswith("blobs/"):
                    self.install(tar(dict(files, **{name: b"corrupt"})), "SHA256 mismatch")
        self.install(tar(layout(ZSTD_LAYER[:12])), "invalid image tar archive")
        self.install(tar({"../bad": b""}), "unsafe")
        self.install(tar({"link": (tarfile.SYMTYPE, "/")}), "unsupported")
        for bad in ({"../bad": b""}, {".wh...": b""}, {".wh..wh.bad": b""},
                    {"link": (tarfile.LNKTYPE, "file/")},
                    {"dir": (tarfile.SYMTYPE, str(self.base)), "dir/escape": b""}):
            self.install(tar(layout(layer, tar(bad))), "")
            self.assertFalse((self.base / "escape").exists())
        for invalid in (b'[{},]', b'[{"Layers":[]}]x', b'["\xff"]', b'["\\ud800"]', b'[01]'):
            self.install(tar({"manifest.json": invalid}), "JSON")

    def test_interrupted_extraction(self):
        archive = self.base / "image.tar"
        archive.write_bytes(tar(layout(tar({f"file{i}": b"x" for i in range(5000)}))))
        with subprocess.Popen([BINARY, "install", "oci", "--as", "guest", "--archive", archive],
                              env=self.env, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
            try:
                deadline = time.monotonic() + 15
                while not list(self.roots.glob(".pdn-install-*/rootfs/file0")):
                    self.assertIsNone(process.poll())
                    self.assertLess(time.monotonic(), deadline)
                    time.sleep(0.002)
                stage, = self.roots.glob(".pdn-install-*")
                self.assertTrue((stage / "oci/index.json").is_file())
            finally:
                if process.poll() is None:
                    process.kill()
        entry, = json.loads(self.cli("recovery", "list", "--json"))["entries"]
        self.assertEqual(entry["status"], "interrupted")
        self.cli("recovery", "clear", entry["id"], "--yes")
        self.assertFalse(stage.exists())
        self.assertFalse(self.root.exists())

    def test_image_options(self):
        install = ("install", "oci", "--as", "guest")
        self.cli(*install, "--archive", "-", "--image", IMAGE, error="exactly one")
        self.cli(*install, "--archive", "-", "--mirror", "127.0.0.1", error="--mirror")
        for distro in ("alpine", "custom"):
            self.cli("install", distro, "--image", IMAGE, error="only install oci")
        local = "http://127.0.0.1:1"
        for ref in ("Team/demo", "team/../demo", "demo:", "demo:-bad", "demo@sha256:abc"):
            with self.subTest(ref=ref):
                self.cli(*install, "--image", ref, "--mirror", local, error="invalid OCI image")
        for mirror in ("ftp://127.0.0.1", "http://user@127.0.0.1", local + "?key", local + "#frag"):
            with self.subTest(mirror=mirror):
                self.cli(*install, "--image", IMAGE, "--mirror", mirror, error="invalid OCI image")

    def test_registry_lifecycle(self):
        lower = tar({"bin/busybox": BUSYBOX.read_bytes(), "bin/sh": (tarfile.SYMTYPE, "busybox"),
                     "root": None, "tmp": None, "gone": b"old", "opaque/lower": b"old"}, "gz")
        upper = tar({".wh.gone": b"", "opaque/new": b"new", "opaque/.wh..wh..opq": b""})
        reg = Registry(self, [(lower, LAYER + "+gzip"), (upper, LAYER)], auth=True)
        amd = dict(descriptor(b"unused", MANIFEST), platform=dict(os="linux", architecture="amd64"))
        arm = dict(descriptor(reg.manifest, MANIFEST),
                   platform=dict(os="linux", architecture="arm64", variant="v8"))
        nested = index(amd, arm)
        child = descriptor(nested, INDEX)
        reg.manifests[child["digest"]] = nested
        reg.manifests["stable"] = index(child)

        channel = self.base / "events"
        self.env.update(PDN_EVENT_FILE=str(channel), PDN_OPERATION_ID="oci-pull")
        self.cli(*reg.args(":stable"))
        del self.env["PDN_EVENT_FILE"], self.env["PDN_OPERATION_ID"]
        events = assert_events(self, channel, "install", "oci-pull", 0, "success")
        stages = [event["stage"] for event in events if event["type"] == "stage"]
        for stage in ("downloading", "verifying", "extracting", "configuring", "publishing"):
            self.assertIn(stage, stages)
        self.assertTrue(any(event["type"] == "progress" for event in events))
        paths = [PREFIX + "manifests/" + ref for ref in ("stable", child["digest"], reg.pin)]
        self.assertEqual(reg.requests[0], (paths[0], None))
        self.assertIsNone(reg.requests[1][1])
        self.assertEqual(reg.queries, [{"service": ["registry"], "scope": ["repository:team/demo:pull"]}])
        self.assertEqual(reg.requests[2:], [(path, "Bearer " + TOKEN) for path in paths + list(reg.blobs)])
        self.assertEqual(reg.cdn_requests, [(path, None) for path in reg.blobs])

        metadata = (self.root / ".pdn-instance").read_text()
        for output in (json.dumps(events), metadata):
            self.assertNotIn(TOKEN, output)
            self.assertNotIn(reg.url, output)
        self.assertIn("sha256=" + digest(reg.manifest), metadata)
        row, = json.loads(self.cli("list", "--json"))["distributions"]
        self.assertEqual(row["instance"]["distro"], "oci")
        self.assertEqual(row["instance"]["sha256"], digest(reg.manifest))
        self.assertIsNone(row["instance"]["source_url"])
        for name in ("gone", "opaque/lower"):
            self.assertFalse((self.root / name).exists())
        self.assertFalse(list(self.root.rglob(".wh.*")))
        self.assertEqual((self.root / "opaque/new").read_bytes(), b"new")
        self.assertEqual(self.cli("exec", "guest", "--", "/bin/sh", "-c", "echo ok"), b"ok\n")
        self.cli("config", "guest", "--show")
        backup = self.base / "backup.tar.gz"
        self.cli("backup", "guest", backup)
        self.cli("restore", "saved", backup)
        self.cli("clone", "saved", "copy")
        self.cli("rename", "copy", "renamed")
        self.assertFalse((self.roots / "copy").exists())
        self.assertEqual(self.cli("exec", "renamed", "--", "/bin/busybox", "cat", "/opaque/new"), b"new")
        for name in ("guest", "saved", "renamed"):
            self.cli("remove", name, "--yes")
        self.assertEqual(json.loads(self.cli("list", "--json"))["distributions"], [])

    def private_registry(self):
        reg = Registry(self, [(tar({"value": b"verified"}), LAYER)], auth=True)
        self.env.update(PDN_OCI_USERNAME="private-user", PDN_OCI_PASSWORD="private:pass!",
                        PDN_EVENT_FILE=str(self.base / "events"), PDN_OPERATION_ID="private-pull")
        self.basic = "Basic " + base64.b64encode(b"private-user:private:pass!").decode()
        return reg

    def check_private_pull(self, reg, error=None):
        stdout = self.cli(*reg.args(), error=error)
        outputs = [stdout, self.stderr, (self.base / "events").read_bytes()]
        if not error:
            self.assertEqual(reg.cdn_requests, [(path, None) for path in reg.blobs])
            outputs.append((self.root / ".pdn-instance").read_bytes())
        for output in outputs:
            for secret in ("private-user", "private:pass!", self.basic[6:], TOKEN):
                self.assertNotIn(secret.encode(), output)

    def test_registry_basic(self):
        reg = self.private_registry()
        reg.expected = self.basic
        reg.challenge = 'Basic realm="private"'
        self.check_private_pull(reg)
        self.assertEqual([a for _, a in reg.requests], [None, self.basic, self.basic])

    def test_registry_basic_token_exchange(self):
        reg = self.private_registry()
        self.check_private_pull(reg)
        self.assertEqual([a for _, a in reg.requests], [None, self.basic, reg.expected, reg.expected])
        self.assertTrue(reg.requests[1][0].startswith("/token?"))

    def test_registry_https_token_service(self):
        reg = self.private_registry()
        service = Registry(self, [], tls=True)
        reg.challenge = f'Bearer realm="{service.url}/token",service="private"'
        self.check_private_pull(reg)
        self.assertEqual(service.requests, [("/token?service=private", self.basic)])
        self.assertEqual([a for _, a in reg.requests], [None, reg.expected, reg.expected])

    def test_registry_rejected_basic(self):
        reg = self.private_registry()
        reg.challenge = 'Basic realm="private"'
        self.check_private_pull(reg, "HTTP 401")
        self.assertEqual([a for _, a in reg.requests], [None, self.basic])

    def test_registry_direct_token(self):
        reg = self.private_registry()
        self.env["PDN_OCI_TOKEN"] = TOKEN
        self.check_private_pull(reg)
        self.assertEqual([a for _, a in reg.requests], [reg.expected, reg.expected])

    def test_registry_rejected_token_no_fallback(self):
        reg = self.private_registry()
        self.env["PDN_OCI_TOKEN"] = TOKEN
        reg.expected = "Bearer different"
        self.check_private_pull(reg, "HTTP 401")
        self.assertEqual(reg.requests, [(PREFIX + "manifests/latest", "Bearer " + TOKEN)])

    def test_registry_reject_insecure_realm(self):
        reg = self.private_registry()
        reg.challenge = f'Bearer realm="{reg.cdn}/token"'
        self.check_private_pull(reg, "HTTP 401")
        self.assertEqual(reg.cdn_requests, [])
        self.assertEqual(reg.requests, [(PREFIX + "manifests/latest", None)])

    def test_registry_reject_header_injection(self):
        reg = self.private_registry()
        self.env["PDN_OCI_TOKEN"] = TOKEN + "\r\nX-Test: injected"
        self.check_private_pull(reg, "invalid OCI token")
        self.assertEqual(reg.requests, [])

    def test_registry_https_pin(self):
        reg = Registry(self, [(tar({"value": b"verified"}), LAYER)], tls=True)
        self.cli(*reg.args("@" + reg.pin))
        self.assertEqual(reg.requests[0], (PREFIX + "manifests/" + reg.pin, None))
        self.assertEqual((self.root / "value").read_bytes(), b"verified")

    def test_registry_missing_platform(self):
        reg = Registry(self, [])
        entry = descriptor(reg.manifest, MANIFEST)
        reg.manifests["latest"] = index(
            dict(entry, platform=dict(os="linux", architecture="amd64")),
            dict(entry, platform=dict(os="linux", architecture="386")))
        self.cli(*reg.args(), error="missing linux/arm64")
        self.assertEqual(reg.requests, [(PREFIX + "manifests/latest", None)])

    def test_registry_zstd_layer(self):
        reg = Registry(self, [(tar({"value": b"first"}), LAYER), (ZSTD_LAYER, LAYER + "+zstd")])
        self.cli(*reg.args())
        self.assertEqual((self.root / "value").read_bytes(), b"zstd")

    def test_registry_bad_manifest_digest(self):
        reg = Registry(self, [(tar({"value": b""}), LAYER)])
        reg.manifests[reg.pin] += b" "
        self.cli(*reg.args("@" + reg.pin), error="manifest SHA256 mismatch")
        self.assertEqual(reg.requests, [(PREFIX + "manifests/" + reg.pin, None)])

    def test_registry_bad_blob_digest(self):
        reg = Registry(self, [(tar({"first": b""}), LAYER), (tar({"second": b""}), LAYER)])
        reg.blobs[next(reversed(reg.blobs))] = tar({"second": b"tampered"})
        self.cli(*reg.args(), error="SHA256 mismatch")
        self.assertEqual(reg.requests[1:], [(path, None) for path in reg.blobs])

    def test_registry_interrupted_download(self):
        reg = Registry(self, [(tar({"large": bytes(65536)}), LAYER)])
        reg.slow = True
        with subprocess.Popen([BINARY, *reg.args()], env=self.env, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE) as process:
            try:
                self.assertTrue(reg.started.wait(10))
                self.assertIsNone(process.poll())
                stage, = self.roots.glob(".pdn-install-*")
                self.assertTrue((stage / "layer.blob").is_file())
            finally:
                if process.poll() is None:
                    process.kill()
                reg.release.set()
            self.assertEqual(process.wait(timeout=5), -signal.SIGKILL)
        entry, = json.loads(self.cli("recovery", "list", "--json"))["entries"]
        self.assertEqual(entry["target"], "guest")
        self.assertEqual(entry["status"], "interrupted")
        self.cli("recovery", "clear", entry["id"], "--yes")
        self.assertEqual(json.loads(self.cli("recovery", "list", "--json"))["entries"], [])
        self.assertFalse(stage.exists())
        self.assertFalse(self.root.exists())
        self.assertFalse((self.roots / ".pdn-downloads").exists())

    def test_options(self):
        for args, error in [(("--archive", "-"), "--as"), (("--as", "guest"), "--archive"),
                            (("--as", "../evil", "--archive", "-"), "invalid instance"),
                            (("--url", "url"), "--url"), (("--sha256", "abc"), "--sha256")]:
            self.cli("install", "OCI", *args, error=error)


if __name__ == "__main__":
    unittest.main()
