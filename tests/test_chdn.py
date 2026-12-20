import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tarfile
import tempfile
import unittest

from test_pdn import BINARY
from test_pdn_custom import BUSYBOX
from test_pdn_events import assert_events
from test_pdn_oci import layout, tar


CHDN = BINARY.with_name("chdn")


def has_root_shell():
    if not shutil.which("su"):
        return False
    try:
        return subprocess.check_output(["su", "-c", "id -u"], stdin=subprocess.DEVNULL,
                                       timeout=5).strip() == b"0"
    except (OSError, subprocess.SubprocessError):
        return False


requires_su = unittest.skipUnless(has_root_shell(), "requires working su")


class ChdnTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="chdn-", dir=os.environ["TMPDIR"])
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.root = self.base / "roots" / "demo"
        self.events = self.base / "events"
        self.env = {"PATH": "/system/bin", "CHDN_ROOTFS_DIR": str(self.root.parent),
                    "PDN_EVENT_FILE": str(self.events), "PDN_OPERATION_ID": "chdn-test"}
        self.archive = self.base / "demo.tar"
        self.archive.write_bytes(tar({"bin/busybox": BUSYBOX.read_bytes(),
                                      "bin/sh": (tarfile.SYMTYPE, "busybox"),
                                      "root": None, "tmp": None, "etc": None}))

    def invoke(self, *args, root=False, binary=CHDN, status=0, pipe_archive=None):
        self.events.unlink(missing_ok=True)
        cmd = [str(binary), *map(str, args)]
        if root:
            cmd = ["su", "-c", shlex.join(["/system/bin/env", *(
                f"{k}={v}" for k, v in self.env.items()), *cmd])]
        if pipe_archive is not None:
            cmd = ["/system/bin/sh", "-c", shlex.join(["cat", str(pipe_archive)]) +
                   " | " + shlex.join(cmd)]
        result = subprocess.run(cmd, env=None if root else self.env, stdin=subprocess.DEVNULL,
                                capture_output=True, text=True, timeout=10)
        if root and self.events.exists():
            data = subprocess.check_output(["su", "-c", shlex.join(["cat", str(self.events)])],
                                           stdin=subprocess.DEVNULL, timeout=5)
            self.events.unlink()
            self.events.write_bytes(data)
        self.assertEqual(result.returncode, status, result.stderr)
        return result

    def remove_privileged_fixture(self):
        subprocess.run(["su", "-c", shlex.join(["rm", "-rf", str(self.base)])],
                       check=True, stdin=subprocess.DEVNULL, timeout=10)

    def test_local_commands(self):
        self.env["CHDN_SU_BIN"] = "/nonexistent/su"
        for args in ((), ("version",), ("--version",), ("-V",), ("help",), ("--help",),
                     ("-h",), ("mirrors",), ("list", "--available"), ("ls", "--json", "--available"),
                     ("install", "--help")):
            with self.subTest(args=args):
                self.invoke(*args)
        for args in (("unknown",), ("install",), ("exec", "demo"), ("list", "--bad")):
            self.assertNotIn("root required", self.invoke(*args, status=2).stderr)

    def test_danger_scope(self):
        self.root.mkdir(parents=True)
        self.env["PDN_ROOTFS_DIR"] = str(self.root.parent)
        self.assertIn("--danger", self.invoke("--help").stdout)
        for binary, command in ((BINARY.with_name("pdn"), "login"), (CHDN, "config"),
                                (CHDN, "list")):
            result = self.invoke(command, "demo", "--danger", binary=binary, status=2)
            self.assertIn("--danger", result.stderr)

    @requires_su
    def test_guest_isolation(self):
        self.addCleanup(self.remove_privileged_fixture)
        self.addCleanup(self.check_mounts)
        toolchain, = Path(os.environ["NDK_PATH"]).glob("toolchains/llvm/prebuilt/*")
        resource, = (toolchain / "lib/clang").iterdir()
        compiler = os.environ.get("CC", "clang")
        flags = ["--target=aarch64-linux-android24", f"--sysroot={toolchain / 'sysroot'}",
                 f"-resource-dir={resource}", "-static"]
        if "-fno-termux-rpath" in subprocess.check_output([compiler, "--help"], text=True):
            flags.append("-fno-termux-rpath")
        probe = self.base / "probe"
        subprocess.run([compiler, *flags, "-x", "c", "-", "-o", probe], check=True, text=True, input=r"""
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#define CHECK(expr) do { if (!(expr)) { perror(#expr); return 1; } } while (0)
int main(void) {
    struct stat st;
    CHECK(lstat("/dev/block", &st) == -1 && errno == ENOENT);
    CHECK(open("/sys/.chdn-test", O_CREAT|O_EXCL|O_WRONLY, 0600) == -1 &&
          (errno == EROFS || errno == EACCES || errno == EPERM));
    CHECK(chroot("/") == -1 && errno == EPERM);
    CHECK(mount("tmpfs", "/tmp", "tmpfs", 0, NULL) == -1 && errno == EPERM);
    CHECK(socket(AF_INET, SOCK_STREAM, 0) >= 0);
    CHECK(open("/dev/shm/test", O_CREAT|O_EXCL|O_RDWR, 0600) >= 0);
    CHECK(chown("/dev/shm/test", 12345, 12345) == 0);
    CHECK(chmod("/dev/shm/test", 0644) == 0);
    return 0;
}
""")
        self.invoke("install", "custom", "--as", "demo", "--archive", self.archive)
        result = self.invoke("exec", "demo", "--bind-ro", f"{probe}:/probe", "--", "sh", "-ec", """
            /probe
            busybox id
            test -c /dev/ptmx
            echo ok >/dev/null
            busybox head -c 8 /dev/zero >/dev/shm/zero
            busybox head -c 8 /dev/urandom >/dev/shm/random
            test "$(busybox wc -c </dev/shm/random)" -eq 8
            test "$(busybox wc -c </dev/shm/zero)" -eq 8
            exec 3</dev/shm/random
            busybox cmp /dev/fd/3 /dev/shm/random
            busybox grep ' /sys sysfs ro,' /proc/mounts
            busybox grep '^Cap' /proc/self/status
        """, root=True)
        self.assertIn("uid=0", result.stdout)
        allowed = sum(1 << bit for bit in (0, 1, 3, 4, 5, 6, 7, 10))
        for key in ("CapInh", "CapPrm", "CapEff", "CapBnd", "CapAmb"):
            mask = int(result.stdout.split(key + ":")[1].split()[0], 16)
            self.assertEqual(mask & ~allowed, 0, key)
        host_block = subprocess.run(["su", "-c", "test -d /dev/block"], timeout=5).returncode == 0
        for command in ("login", "exec"):
            result = self.invoke(command, "demo", "--danger", "--", "sh", "-ec",
                                 "busybox id; if test -d /dev/block; then echo block; fi", root=True)
            self.assertIn("uid=0", result.stdout)
            self.assertEqual("block" in result.stdout.splitlines(), host_block)

    def test_version(self):
        for option in ("version", "--version"):
            self.assertRegex(self.invoke(option).stdout, r"^chroot-distro-nolib \d+\.\d+\.\d+\n$")
        self.assertEqual(CHDN.read_bytes(), CHDN.with_name("chroot-distro-nolib").read_bytes())

    @requires_su
    def test_default_storage_isolation(self):
        self.addCleanup(self.remove_privileged_fixture)
        self.env.pop("CHDN_ROOTFS_DIR")
        self.assertIn("set CHDN_ROOTFS_DIR or HOME", self.invoke("list", status=2).stderr)
        self.env["HOME"] = str(self.base)
        pdn = BINARY.with_name("pdn")
        shared = self.base / ".local/share/pdn/rootfs"
        private = self.base / ".local/share/chdn/rootfs"
        self.invoke("install", "custom", "--as", "original", "--archive", self.archive, binary=pdn)
        self.assertTrue((shared / "original/bin/sh").exists())
        self.env["PDN_ROOTFS_DIR"] = str(shared)
        self.assertEqual(json.loads(self.invoke("list", "--json").stdout)["distributions"], [])
        self.invoke("install", "custom", "--as", "demo", "--archive", self.archive)
        self.env["CHDN_ROOTFS_DIR"] = str(private)
        self.assertEqual(json.loads(self.invoke("list", "--json").stdout)["distributions"][0]["name"], "demo")
        self.env.pop("PDN_ROOTFS_DIR")
        entries = json.loads(self.invoke("list", "--json", binary=pdn).stdout)["distributions"]
        self.assertEqual([entry["name"] for entry in entries], ["original"])
        self.env["CHDN_ROOTFS_DIR"] = str(shared)
        self.assertEqual(json.loads(self.invoke("list", "--json").stdout)["distributions"], entries)

    @requires_su
    def test_management(self):
        self.addCleanup(self.remove_privileged_fixture)
        self.invoke("install", "custom", "--as", "demo", "--archive", self.archive)
        oci = self.base / "oci.tar"
        oci.write_bytes(tar(layout(self.archive.read_bytes())))
        self.invoke("install", "oci", "--as", "image", "--archive", oci)
        self.invoke("config", "demo", "--env", "VALUE=saved", "-w", "/tmp")
        self.assertEqual(json.loads(self.invoke("config", "demo").stdout)["env"], ["VALUE=saved"])
        backup = self.base / "backup.tar.gz"
        self.invoke("backup", "demo", backup)
        self.invoke("remove", "demo", "--yes")
        self.invoke("restore", "demo", backup)
        self.invoke("clone", "demo", "copy")
        self.invoke("rename", "copy", "renamed")
        entries = json.loads(self.invoke("list", "--json").stdout)["distributions"]
        self.assertEqual({item["name"] for item in entries}, {"demo", "image", "renamed"})

    @unittest.skipIf(os.geteuid() == 0, "requires unprivileged invocation")
    def test_su_override(self):
        self.env["CHDN_SU_BIN"] = "/nonexistent/su"
        for args in (("list",), ("ls", "--json"), ("cache", "list"), ("recovery", "list"),
                     ("uninstall", "demo", "-y"), ("config", "demo"), ("login", "demo")):
            with self.subTest(args=args):
                self.assertIn("root required", self.invoke(*args, status=2).stderr)
        # A shell accepts -c but keeps our UID. The re-executed CLI must stop.
        self.env["CHDN_SU_BIN"] = "/system/bin/sh"
        self.assertIn("su did not grant root", self.invoke("list", status=2).stderr)

    @unittest.skipIf(os.geteuid() == 0, "requires unprivileged invocation")
    def test_requires_root(self):
        for key, value, reason in (("CHDN_NO_AUTO_SU", "1", "disabled"),
                                   ("CHDN_AUTO_SU", "0", "disabled"),
                                   ("CHDN_AUTO_SU_ATTEMPTED", "1", "did not grant root")):
            self.env[key] = value
            result = self.invoke("exec", "demo", "--", "id", status=2)
            self.assertIn(reason, result.stderr)
            del self.env[key]
        self.assertIn("su -c", result.stderr)
        assert_events(self, self.events, "exec", "chdn-test", 2, "manager_error")
        self.assertEqual(json.loads(self.events.read_text().splitlines()[-1])["code"], "root_required")

    @requires_su
    @unittest.skipIf(os.geteuid() == 0, "requires an app-owned channel")
    def test_app_event_channel(self):
        uid = os.geteuid()
        for case in ("valid", "wrong_uid", "public", "nonempty", "symlink"):
            with self.subTest(case=case):
                target = self.base / case
                target.touch(mode=0o600)
                target.chmod(0o644 if case == "public" else 0o600)
                if case == "nonempty":
                    target.write_bytes(b"keep")
                path = target
                if case == "symlink":
                    path = self.base / "link"
                    path.symlink_to(target)
                before = target.stat()
                env = dict(self.env, PDN_EVENT_FILE=str(path),
                           CHDN_EVENT_OWNER_UID=str(uid + (case == "wrong_uid")))
                cmd = ["/system/bin/env", *(f"{k}={v}" for k, v in env.items()), str(CHDN), "version"]
                result = subprocess.run(["su", "-c", shlex.join(cmd)], stdin=subprocess.DEVNULL,
                                        capture_output=True, text=True, timeout=10)
                self.assertTrue(os.path.samestat(before, target.stat()))
                self.assertEqual(target.stat().st_uid, uid)
                if case == "valid":
                    self.assertEqual(result.returncode, 0, result.stderr)
                    assert_events(self, target, "version", "chdn-test", 0, "success")
                else:
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertIn("event channel unavailable", result.stderr)
                    self.assertEqual(target.read_bytes(), b"keep" if case == "nonempty" else b"")

    def pdn_backup(self, entries):
        path = self.base / "pdn.tar.gz"
        path.write_bytes(tar({"bin/busybox": BUSYBOX.read_bytes(),
                              "bin/sh": (tarfile.SYMTYPE, "busybox"),
                              "root": None, "tmp": None, "etc": None,
                              **entries}, compression="gz"))
        return path

    def migrate(self, stream=False):
        backup = self.pdn_backup({
            "bin/first": (tarfile.SYMTYPE, "/etc/.l2s.shared"),
            "etc/.l2s.shared": b"shared\n",
            "bin/second": (tarfile.SYMTYPE, "../etc/.l2s.shared"),
            "etc/.proot.l2s.single": b"single\n",
            "etc/third": (tarfile.SYMTYPE, ".proot.l2s.single"),
        })
        self.root.parent.mkdir()
        self.addCleanup(self.remove_migration)
        self.addCleanup(self.check_mounts)
        self.invoke("restore", "demo", "-" if stream else backup, "--from-pdn",
                    root=not stream, pipe_archive=backup if stream else None)
        assert_events(self, self.events, "restore", "chdn-test", 0, "success")

        # Inspect the root-owned tree without changing its ownership or modes.
        paths = ["/bin/first", "/bin/second", "/etc/third"]
        login = ("login", "demo", "--", "/bin/busybox")
        result = self.invoke(*login, "stat", "-c", "%d:%i %h %F", *paths, root=True)
        first, second, third = [row.split(maxsplit=2) for row in result.stdout.splitlines()]
        for _, _, kind in (first, second, third):
            self.assertEqual(kind, "regular file")
        self.assertEqual(first, second)
        self.assertGreaterEqual(int(first[1]), 2)
        self.assertEqual(int(third[1]), 1)
        result = self.invoke(*login, "cat", *paths, root=True)
        self.assertEqual(result.stdout, "shared\nshared\nsingle\n")
        find = ["find", str(self.root), "-name", ".l2s.*", "-o", "-name", ".proot.l2s.*"]
        self.assertEqual(subprocess.check_output(["su", "-c", shlex.join(find)],
                                                 stdin=subprocess.DEVNULL, timeout=5), b"")

    def remove_migration(self):
        if self.root.exists():
            self.invoke("remove", "demo", "--yes", root=True)

    @requires_su
    def test_migrate_archive(self):
        self.migrate()

    @requires_su
    def test_migrate_stdin(self):
        self.migrate(stream=True)

    @requires_su
    def test_migration_rejects_invalid_links(self):
        self.addCleanup(self.remove_privileged_fixture)
        for case, links in {
            "escape": {"bin/.l2s.bad": "../../etc/passwd", "bin/ref": ".l2s.bad"},
            "traversal": {"bin/ref": "../../etc/.l2s.escape"},
            "missing": {"bin/ref": "/etc/.proot.l2s.missing"},
            "cycle": {"etc/.l2s.a": ".l2s.b", "etc/.l2s.b": ".l2s.a"},
        }.items():
            with self.subTest(case=case):
                backup = self.pdn_backup({name: (tarfile.SYMTYPE, link) for name, link in links.items()})
                self.invoke("restore", "demo", backup, "--from-pdn", status=2)
                events = assert_events(self, self.events, "restore", "chdn-test", 2, "manager_error")
                self.assertEqual(events[-1]["code"], "archive_unsafe")
                self.assertFalse(os.path.lexists(self.root))
                self.assertEqual(list(self.root.parent.glob(".pdn-install-*")), [])

    def test_pdn_rejects_migration_flag(self):
        self.env["PDN_ROOTFS_DIR"] = str(self.root.parent)
        result = self.invoke("restore", "demo", self.pdn_backup({}), "--from-pdn",
                             binary=BINARY.with_name("pdn"), status=2)
        self.assertIn("invalid option", result.stderr)
        self.assertFalse(self.root.exists())

    @requires_su
    def test_live_shared_rootfs(self):
        self.env["PDN_ROOTFS_DIR"] = self.env["CHDN_ROOTFS_DIR"]
        self.invoke("install", "custom", "--as", "demo", "--archive", self.archive,
                    binary=BINARY.with_name("pdn"))
        self.addCleanup(self.check_mounts)
        (self.root / "bin/id").symlink_to("busybox")
        result = self.invoke("login", "demo", "--", "id")
        self.assertIn("uid=0", result.stdout)
        assert_events(self, self.events, "login", "chdn-test", 0, "success")
        literal = "a'b $HOME `id` $(id)\nnext"
        self.assertEqual(self.invoke("exec", "demo", "--", "busybox", "printf", "%s", literal).stdout, literal)
        writable = self.base / "writable"
        writable.mkdir()
        self.invoke("config", "demo", "--env", "VALUE=pdn", binary=BINARY.with_name("pdn"))
        result = self.invoke("exec", "demo", "--", "sh", "-c", 'echo "$VALUE"', root=True)
        self.assertEqual(result.stdout.strip(), "pdn")
        self.invoke("config", "demo", "-w", "/tmp", "--env", "VALUE=saved",
                    "--bind-ro", f"{self.archive}:/file")
        self.assertEqual(json.loads(self.invoke("config", "demo").stdout)["bind-ro"],
                         [f"{self.archive}:/file"])
        self.invoke("exec", "demo", "--", "true", binary=BINARY.with_name("pdn"), status=2)
        result = self.invoke("exec", "demo", "-b", f"{writable}:/rw",
                             "--bind-ro", f"{writable}:/ro", "--", "sh", "-ec", """
            busybox id
            busybox grep '^Uid:' /proc/self/status
            echo "$PWD $VALUE"
            echo hello >/rw/value
            busybox cat /ro/value
            if echo bad >/ro/new; then exit 1; fi
            if echo bad >/file; then exit 1; fi
            busybox grep ' /dev/shm tmpfs ' /proc/mounts
            test -c /dev/pts/ptmx || test -d /dev/pts
        """, root=True)
        self.assertIn("uid=0", result.stdout)
        self.assertRegex(result.stdout, r"Uid:\s+0\s+0")
        self.assertIn("/tmp saved\nhello", result.stdout)
        self.assertEqual(result.stderr.lower().count("read-only file system"), 2, result.stderr)
        self.assertEqual((writable / "value").read_text(), "hello\n")
        assert_events(self, self.events, "exec", "chdn-test", 0, "success")
        self.check_mounts()
        # pdn creates private 0700 directories. Grant this fixture traversal for a different UID.
        self.root.chmod(0o755)
        (self.root / "bin").chmod(0o755)
        result = self.invoke("login", "demo", "--no-config", "--user", "12345:12346",
                             "--", "/bin/busybox", "id", root=True)
        for field in ("uid=12345", "gid=12346", "3003", "3004"):
            self.assertIn(field, result.stdout)
        (self.root / "etc/passwd").write_text("guest:x:12345:12346:Guest:/tmp:/bin/sh\n")
        result = self.invoke("exec", "demo", "--user", "guest", "--no-config", "--env", "EXTRA=ok",
                             "--", "sh", "-c", 'echo "$USER $LOGNAME $HOME $SHELL $TMPDIR $EXTRA ${VALUE-unset}"',
                             root=True)
        self.assertEqual(result.stdout.strip(), "guest guest /tmp /bin/sh /tmp ok unset")
        self.invoke("login", "demo", "--no-config", root=True)
        self.invoke("exec", "demo", "--", "/missing", root=True, status=2)
        assert_events(self, self.events, "exec", "chdn-test", 2, "manager_error")
        self.invoke("exec", "demo", "--", "sh", "-c", "exit 17", root=True, status=17)
        assert_events(self, self.events, "exec", "chdn-test", 17, "guest_exit")
        (self.root / "escape").symlink_to(writable)
        for dest in ("/escape/out", "/../out", "/escape"):
            self.invoke("exec", "demo", "-b", f"{writable}:{dest}", "--", "true",
                        root=True, status=2)
            assert_events(self, self.events, "exec", "chdn-test", 2, "manager_error")
        self.assertFalse((writable / "out").exists())

    def check_mounts(self):
        self.assertNotIn(str(self.base), Path("/proc/mounts").read_text())
        mounts = subprocess.check_output(["su", "-c", "cat /proc/mounts"], timeout=5,
                                         stdin=subprocess.DEVNULL, text=True)
        self.assertNotIn(str(self.base), mounts)


if __name__ == "__main__":
    unittest.main()
