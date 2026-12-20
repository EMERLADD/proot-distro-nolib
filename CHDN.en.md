# chroot-distro-nolib

[简体中文](CHDN.md) | English · [← PDN for rootless Android](README.en.md)

**Run Linux on rooted ARM64 Android.** `chdn` is a standalone distribution manager and runner. Install Alpine, Ubuntu, Debian or Arch and run commands through the kernel’s `chroot` with no Termux, PRoot or talloc dependency.

[![Download ARM64](https://img.shields.io/badge/Download-Android_ARM64-238636?style=for-the-badge)](https://github.com/EMERLADD/proot-distro-nolib/releases)
[![Quick start](https://img.shields.io/badge/Quick_start-0969da?style=for-the-badge)](#2-quick-start)

## Contents

[What is CHDN?](#0-what-is-chdn) · [Requirements](#1-requirements-and-downloads) · [Quick start](#2-quick-start) · [Sources](#3-distribution-sources) · [Storage](#4-storage-and-migration) · [Android SDK](#android-sdk) · [Build and licenses](#5-build-and-licenses)

## 0. What is CHDN?

- **Near-native syscall speed**. Linux programs call the Android kernel directly, without PRoot tracing each system call.
- **Private mounts**. Each session uses `unshare(CLONE_NEWNS)` and marks the mount tree `MS_REC | MS_PRIVATE`. Mounts disappear when the last process in the namespace exits. This prevents a leftover session mount from exposing `/sdcard` to recursive rootfs cleanup.
- **Read-only host access**. The kernel enforces `--bind-ro`. A writable `--bind` lets guest commands change or delete host files immediately. Use read-only access for shared storage.
- **Android networking**. When `--user` selects a nonzero UID, CHDN adds the supplementary groups `AID_INET` (3003) and `AID_NET_RAW` (3004).

### Default isolation and its limits

`chdn login` and `chdn exec` start hardened sessions by default. Each session gets a minimal `/dev` with common character devices, terminals and shared memory. It hides `/dev/block` and mounts `/sys` read-only. CHDN removes dangerous capabilities from the bounding and active sets, blocking direct `chroot` and `mount` escape attempts even as guest root. If hardening fails, startup stops.

**Use trusted images and commands only.** Most Android kernels disable `CONFIG_PID_NS`. CHDN shares the host PID and network namespaces. Do not rely on it as a security sandbox for malicious root code. Use `chdn login alpine --user 1000:1000` to run routine tasks with fewer privileges.

Use `chdn login alpine --danger` or `chdn exec alpine --danger -- COMMAND` only when a trusted task needs raw host devices, writable `/sys` or the host root process’s full capabilities. The flag applies to one invocation and cannot be saved with `config`. The Android SDK defaults to hardened sessions. Calling `config.withDanger(true)` returns a new configuration with hardening disabled.

## 1. Requirements and downloads

Use ARM64 Android with working `su` access through Magisk, KernelSU or APatch. The kernel and SELinux policy must allow mount namespaces, mounts and chroot.

Download `chdn` or its identical alias `chroot-distro-nolib` from [GitHub Releases](https://github.com/EMERLADD/proot-distro-nolib/releases). Verify the file against `SHA256SUMS`, place it in a root-controlled executable directory on your shell’s `PATH` and give it mode `0755`. Keep the rootfs on internal Linux storage with Unix permissions and symlink support.

## 2. Quick start

Run these commands directly from Termux or an Android shell. CHDN requests root through `su` for instance management, installed listings and guest sessions. Approve the request in your root manager. Help, version, `mirrors` and `list --available` work without root.

CHDN resolves `CHDN_ROOTFS_DIR` before elevation, using the caller’s `$HOME/.local/share/chdn/rootfs` by default. If your shell has no `HOME`, export an absolute `CHDN_ROOTFS_DIR`. To use an existing installation created in a root shell, point it at that store. Set `CHDN_SU_BIN` to a trusted absolute path to override `su`. Set `CHDN_NO_AUTO_SU=1` or `CHDN_AUTO_SU=0` to require an existing root shell for privileged commands.

```sh
chdn version
chdn list --available
chdn install alpine
chdn exec alpine -- cat /etc/os-release
chdn login alpine
```

Type `exit` to return to Android. To inspect downloads from Linux, bind just the directory you need. The source must be visible to your root shell.

```sh
chdn login alpine --bind-ro /sdcard/Download:/downloads
```

## 3. Distribution sources

| Source | How to install |
| --- | --- |
| Built-in | Choose `alpine`, `ubuntu`, `debian` or `arch`. Use `--mirror auto` to select a mirror for the pinned archive. |
| Custom ARM64 rootfs | Supply a local file with `--archive`, stdin with `--archive -`, or HTTP/HTTPS with `--url`. Supports `.tar`, `.tar.gz`, `.tar.xz` and `.tar.zst`. Use `--sha256` to verify a known digest. |
| OCI / Docker | Pull with `--image` and optionally set a registry host or URL with `--mirror`. Import a local `docker save` or OCI layout tar with `--archive`. |

```sh
chdn install custom --as lab --archive /data/local/tmp/rootfs.tar.xz
chdn install oci --as tools --image alpine:3.21
chdn install oci --as offline --archive /data/local/tmp/image.tar
```

For a private registry, set `PDN_OCI_TOKEN` or both `PDN_OCI_USERNAME` and `PDN_OCI_PASSWORD` in the environment that runs CHDN. Automatic elevation includes these values in the `su -c` command, which your root manager may log. For sensitive credentials, set them inside a trusted root shell and run CHDN there.

## 4. Storage and migration

### Migrating from pdn (PRoot) to chdn (chroot)

Stop the source session. Run `pdn backup <name> <archive>` as the PDN owner and `chdn restore <name> <archive|-> --from-pdn` with automatic elevation in a separate CHDN store. Pick a fresh destination name and a path both users can access. Choose either a file or a direct pipe.

```sh
pdn backup alpine /data/local/tmp/alpine.tar.gz
chdn restore alpine /data/local/tmp/alpine.tar.gz --from-pdn
```

```sh
pdn backup alpine - | chdn restore alpine - --from-pdn
```

During restore, `--from-pdn` validates the backing paths in the extracted tree, reconstructs symlinks pointing to `.l2s.*` or `.proot.l2s.*` files as real hard links and removes obsolete backing files. The original PDN instance stays untouched. Check the new instance with `chdn exec alpine -- cat /etc/os-release`.

> [!WARNING]
> **Sharing a rootfs with PDN**
>
> CHDN uses `CHDN_ROOTFS_DIR`, defaulting to `$HOME/.local/share/chdn/rootfs`. PDN uses `PDN_ROOTFS_DIR`, defaulting to `$HOME/.local/share/pdn/rootfs`. To opt in, set `CHDN_ROOTFS_DIR` to the absolute path of PDN’s rootfs base directory.
>
> - **Hard links**. PRoot’s `l2s` (`--link2symlink`) can leave `.l2s.*` symlinks that emulate hard links. Kernel chroot treats them as ordinary symlinks. Paths can break or behave differently.
> - **Ownership**. CHDN can create real `root:root` files that the unprivileged PDN App UID cannot read or modify. Conversely, App-owned files can deny access to a different guest UID in CHDN.
>
> **Keep separate directories.** For migration, stop the source session, use `backup` and `restore` into a fresh instance, then check links and permissions before retiring the original.

Export a fixed storage path in your current shell to use it for subsequent commands.

```sh
export CHDN_ROOTFS_DIR=/data/local/chdn/rootfs
chdn install debian --mirror auto
chdn backup debian /data/local/chdn/debian.tar.gz
chdn restore debian-copy /data/local/chdn/debian.tar.gz
chdn list
```

## Android SDK

**Process ownership and isolation** · The SDK launches `libchdn.so` through `su` as a separate root process. The app keeps its UID and loads only the PTY bridge `libchdnptyjni.so` through JNI. See [process ownership and isolation](README.en.md#process-ownership--isolation).

The `io.github.emerladd:chdn-engine:1.3.0` SDK (package `id.or.oo.chdn.engine`) runs independently of `pdn-engine`. Its ARM64 AAR ships only `libchdn.so` and `libchdnptyjni.so`, with no PRoot or talloc dependency. Both SDKs can coexist without native filename collisions.

For Android 9+ with root access, use the matching `chdn-engine-1.3.0.aar` with the Kotlin standard library or the Maven coordinate above when available. Set `android.packaging.jniLibs.useLegacyPackaging = true` in the app so Android extracts the executable. Implement `ChdnHost` with `nativeLibDir` from `File(context.applicationInfo.nativeLibraryDir)`, private `prefixDir`, `homeDir`, `cacheDir`, and the app’s `packageName`. Override `suBinary` if it differs from `/system/bin/su`.

Run these examples on a worker thread with Alpine installed in the SDK store. Pass existing directories for writable `work` and read-only `data`. Use `catalog.installed()` to list instances and `documents.backup("alpine", output, events)` to export to an output stream. Close the terminal session when finished.

### Kotlin

```kotlin
import id.or.oo.chdn.engine.*
import java.io.File

fun openShell(host: ChdnHost, work: File, data: File,
              events: ChdnListener, terminal: ChdnTerminalListener): ChdnTerminalSession {
    val config = ChdnConfiguration("root", "/workspace", listOf(
        ChdnBind(work, "/workspace"), ChdnBind(data, "/data-in", true)
    ), emptyMap())
    val runtime = ChdnRuntime(host, configuration = config)
    val catalog: ChdnCatalog = runtime.catalog()
    val documents: ChdnDocuments = runtime.documents()
    check(ChdnOperations(runtime).run(runtime.version(), events).isSuccess)
    return ChdnTerminal(runtime).start(runtime.login("alpine"), 24, 80, terminal)
}
```

### Java

```java
import id.or.oo.chdn.engine.*;
import java.io.File;
import java.io.IOException;
import java.util.Arrays;
import java.util.Collections;

class Shell {
    static ChdnTerminalSession open(ChdnHost host, File work, File data,
            ChdnListener events, ChdnTerminalListener terminal)
            throws IOException, InterruptedException {
        ChdnConfiguration config = new ChdnConfiguration("root", "/workspace",
            Arrays.asList(new ChdnBind(work, "/workspace"),
                          new ChdnBind(data, "/data-in", true)), Collections.emptyMap());
        ChdnRuntime runtime = new ChdnRuntime(host, config);
        ChdnCatalog catalog = runtime.catalog();
        ChdnDocuments documents = runtime.documents();
        ChdnResult result = new ChdnOperations(runtime).run(runtime.version(), events);
        if (!result.isSuccess()) throw new IOException(result.getMessage());
        return new ChdnTerminal(runtime).start(runtime.login("alpine"), 24, 80, terminal);
    }
}
```

### Import a PDN backup

For a file, call `ChdnOperations(runtime).run(runtime.migrateFromPdnArchive("lab", archive), events)` in Kotlin. For a pipe, start the builder returned by `runtime.migrateFromPdnStdin("lab")`, drain stdout and stderr concurrently, write the backup to the process’s stdin, close stdin and check the exit status. For an Android document, `documents.migrateFromPdn("lab", resolver, uri, events)` handles streaming and returns a `ChdnResult`. It also accepts an `InputStream` or `ParcelFileDescriptor` in place of `resolver, uri`. All three paths apply `--from-pdn`.

## 5. Build and licenses

Run `make build` to produce `build/proot-distro-nolib/arm64/chdn`. See the [build guide](docs/pdn-build-and-release.en.md) and [rootfs sources](docs/pdn-rootfs-sources.md).

Standalone CHDN links neither GPL PRoot nor LGPL talloc. Its bundled dependencies use permissive licenses and include curl, Mbed TLS, libarchive, zlib, XZ Utils (0BSD) and zstd (BSD-3-Clause). See [LICENSE](LICENSE) and the component notices for redistribution terms.
