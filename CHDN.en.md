# chroot-distro-nolib

[简体中文](CHDN.md) | English · [← PDN for rootless Android](README.en.md)

**Run Linux on rooted ARM64 Android.** `chdn` is a standalone distribution manager and runner. Install Alpine, Ubuntu, Debian or Arch and run commands through the kernel’s `chroot` with no Termux, PRoot or talloc dependency.

[![Download ARM64](https://img.shields.io/badge/Download-Android_ARM64-238636?style=for-the-badge)](https://github.com/EMERLADD/proot-distro-nolib/releases)
[![Quick start](https://img.shields.io/badge/Quick_start-0969da?style=for-the-badge)](#2-quick-start)

## Contents

[What is CHDN?](#0-what-is-chdn) · [Requirements](#1-requirements-and-downloads) · [Quick start](#2-quick-start) · [Sources](#3-distribution-sources) · [Storage](#4-storage-and-migration) · [Build and licenses](#5-build-and-licenses)

## 0. What is CHDN?

- **Near-native syscall speed**. Linux programs call the Android kernel directly, without PRoot tracing each system call.
- **Private mounts**. Each session uses `unshare(CLONE_NEWNS)` and marks the mount tree `MS_REC | MS_PRIVATE`. Mounts disappear when the last process in the namespace exits. This prevents a leftover session mount from exposing `/sdcard` to recursive rootfs cleanup.
- **Read-only host access**. The kernel enforces `--bind-ro`. A writable `--bind` lets guest commands change or delete host files immediately. Use read-only access for shared storage.
- **Android networking**. When `--user` selects a nonzero UID, CHDN adds the supplementary groups `AID_INET` (3003) and `AID_NET_RAW` (3004).

## 1. Requirements and downloads

Use ARM64 Android with working `su` access through Magisk, KernelSU or APatch. The kernel and SELinux policy must allow mount namespaces, mounts and chroot. **Only run trusted rootfs images and commands.** Guest root has real privileges on the device.

Download `chdn` or its identical alias `chroot-distro-nolib` from [GitHub Releases](https://github.com/EMERLADD/proot-distro-nolib/releases). Verify the file against `SHA256SUMS`, place it in a root-controlled executable directory on the root shell’s `PATH` and give it mode `0755`. Keep the rootfs on internal Linux storage with Unix permissions and symlink support.

## 2. Quick start

Run these commands from an Android shell. Use the same root environment for installation and login so both see the same `HOME`.

```sh
su -c 'chdn version'
su -c 'chdn list --available'
su -c 'chdn install alpine --mirror auto'
su -c 'chdn exec alpine -- cat /etc/os-release'
su -c 'chdn login alpine'
```

Type `exit` to return to Android. To inspect downloads from Linux, bind just the directory you need. The source must be visible to your root shell.

```sh
su -c 'chdn login alpine --bind-ro /sdcard/Download:/downloads'
```

## 3. Distribution sources

| Source | How to install |
| --- | --- |
| Built-in | Choose `alpine`, `ubuntu`, `debian` or `arch`. Use `--mirror auto` to select a mirror for the pinned archive. |
| Custom ARM64 rootfs | Supply a local file with `--archive`, stdin with `--archive -`, or HTTP/HTTPS with `--url`. Supports `.tar`, `.tar.gz`, `.tar.xz` and `.tar.zst`. Use `--sha256` to verify a known digest. |
| OCI / Docker | Pull with `--image` and optionally set a registry host or URL with `--mirror`. Import a local `docker save` or OCI layout tar with `--archive`. |

```sh
su -c 'chdn install custom --as lab --archive /data/local/tmp/rootfs.tar.xz'
su -c 'chdn install oci --as tools --image alpine:3.21'
su -c 'chdn install oci --as offline --archive /data/local/tmp/image.tar'
```

For a private registry, set `PDN_OCI_TOKEN` or both `PDN_OCI_USERNAME` and `PDN_OCI_PASSWORD` in the environment that runs CHDN. Check which variables survive `su`. Keep credentials out of shell history.

## 4. Storage and migration

> [!WARNING]
> **Sharing a rootfs with PDN**
>
> CHDN uses `CHDN_ROOTFS_DIR`, defaulting to `$HOME/.local/share/chdn/rootfs`. PDN uses `PDN_ROOTFS_DIR`, defaulting to `$HOME/.local/share/pdn/rootfs`. To opt in, set `CHDN_ROOTFS_DIR` to the absolute path of PDN’s rootfs base directory. Check the path before switching users because `su` can change `HOME`.
>
> - **Hard links**. PRoot’s `l2s` (`--link2symlink`) can leave `.l2s.*` symlinks that emulate hard links. Kernel chroot treats them as ordinary symlinks. Paths can break or behave differently.
> - **Ownership**. CHDN can create real `root:root` files that the unprivileged PDN App UID cannot read or modify. Conversely, App-owned files can deny access to a different guest UID in CHDN.
>
> **Keep separate directories.** For migration, stop the source session, use `backup` and `restore` into a fresh instance, then check links and permissions before retiring the original.

To choose a fixed storage path, set it inside the root shell for every command. For example, in a root shell opened with `su`:

```sh
export CHDN_ROOTFS_DIR=/data/local/chdn/rootfs
chdn install debian --mirror auto
chdn backup debian /data/local/chdn/debian.tar.gz
chdn restore debian-copy /data/local/chdn/debian.tar.gz
chdn list
```

## 5. Build and licenses

Run `make build` to produce `build/proot-distro-nolib/arm64/chdn`. See the [build guide](docs/pdn-build-and-release.en.md) and [rootfs sources](docs/pdn-rootfs-sources.md).

Standalone CHDN links neither GPL PRoot nor LGPL talloc. Its bundled dependencies use permissive licenses and include curl, Mbed TLS, libarchive, zlib, XZ Utils (0BSD) and zstd (BSD-3-Clause). See [LICENSE](LICENSE) and the component notices for redistribution terms.
