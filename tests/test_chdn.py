import json
import os
from pathlib import Path
import shlex
import subprocess
import tarfile
import tempfile
import unittest

from test_pdn import BINARY, PROJECT
from test_pdn_custom import BUSYBOX
from test_pdn_events import assert_events
from test_pdn_oci import layout, tar


CHDN = BINARY.with_name("chdn")


class ChdnTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="chdn-", dir=PROJECT / "build")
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

    def invoke(self, *args, root=False, binary=CHDN, status=0):
        self.events.unlink(missing_ok=True)
        cmd = [str(binary), *map(str, args)]
        if root:
            cmd = ["su", "-c", shlex.join(["/system/bin/env", *(
                f"{k}={v}" for k, v in self.env.items()), *cmd])]
        result = subprocess.run(cmd, env=None if root else self.env, stdin=subprocess.DEVNULL,
                                capture_output=True, text=True, timeout=10)
        if root and self.events.exists():
            data = subprocess.check_output(["su", "-c", shlex.join(["cat", str(self.events)])],
                                           stdin=subprocess.DEVNULL, timeout=5)
            self.events.unlink()
            self.events.write_bytes(data)
        self.assertEqual(result.returncode, status, result.stderr)
        return result

    def test_version(self):
        for option in ("version", "--version"):
            self.assertRegex(self.invoke(option).stdout, r"^chroot-distro-nolib \d+\.\d+\.\d+\n$")
        self.assertEqual(CHDN.read_bytes(), CHDN.with_name("chroot-distro-nolib").read_bytes())

    def test_default_storage_isolation(self):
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
        self.assertTrue((private / "demo/bin/sh").exists())
        self.env.pop("PDN_ROOTFS_DIR")
        self.env["CHDN_ROOTFS_DIR"] = str(private)
        entries = json.loads(self.invoke("list", "--json", binary=pdn).stdout)["distributions"]
        self.assertEqual([entry["name"] for entry in entries], ["original"])
        self.env["CHDN_ROOTFS_DIR"] = str(shared)
        self.assertEqual(json.loads(self.invoke("list", "--json").stdout)["distributions"], entries)

    def test_management(self):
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
    def test_requires_root(self):
        result = self.invoke("exec", "demo", "--", "id", status=2)
        self.assertIn("su -c", result.stderr)
        assert_events(self, self.events, "exec", "chdn-test", 2, "manager_error")
        self.assertEqual(json.loads(self.events.read_text().splitlines()[-1])["code"], "root_required")

    def test_live_shared_rootfs(self):
        self.env["PDN_ROOTFS_DIR"] = self.env["CHDN_ROOTFS_DIR"]
        self.invoke("install", "custom", "--as", "demo", "--archive", self.archive,
                    binary=BINARY.with_name("pdn"))
        self.addCleanup(self.check_mounts)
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
