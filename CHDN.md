# chroot-distro-nolib

简体中文 | [English](CHDN.en.md) · [← 返回免 root 版 PDN](README.md)

**在已获取 root 权限的 ARM64 Android 设备上运行 Linux。** `chdn` 是独立的 Linux 发行版管理与运行工具。通过内核 `chroot` 运行 Alpine、Ubuntu、Debian 或 Arch，无需 Termux、PRoot 或 talloc。

[![下载 ARM64](https://img.shields.io/badge/Download-Android_ARM64-238636?style=for-the-badge)](https://github.com/EMERLADD/proot-distro-nolib/releases)
[![快速开始](https://img.shields.io/badge/%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-0969da?style=for-the-badge)](#2-快速开始)

## 目录

[认识 CHDN](#0-认识-chdn) · [运行要求](#1-运行要求与下载) · [快速开始](#2-快速开始) · [发行版来源](#3-发行版来源) · [存储与迁移](#4-存储与迁移) · [构建与许可](#5-构建与许可)

## 0. 认识 CHDN

- **接近原生的系统调用速度**。Linux 程序直接调用 Android 内核，省去 PRoot 逐次跟踪系统调用的开销。
- **独立挂载命名空间**。每个会话通过 `unshare(CLONE_NEWNS)` 创建命名空间，再用 `MS_REC | MS_PRIVATE` 将整棵挂载树设为私有。命名空间内最后一个进程退出后，挂载自动消失，避免清理 rootfs 时因会话挂载残留而递归误删 `/sdcard`。
- **内核强制只读**。用 `--bind-ro` 只读访问宿主目录。使用可写的 `--bind` 时，Linux 中的命令可以直接修改或删除宿主文件。访问共享存储时建议使用只读挂载。
- **Android 网络权限**。用 `--user` 指定非零 UID 时，CHDN 会添加 `AID_INET`（3003）和 `AID_NET_RAW`（3004）两个附加组。

## 1. 运行要求与下载

需要 ARM64 Android 设备，可通过 Magisk、KernelSU 或 APatch 使用 `su`。内核和 SELinux 策略须允许创建挂载命名空间、执行挂载和 chroot。**请仅运行可信的 rootfs 和命令。** Linux 中的 root 拥有设备上的真实权限。

从 [GitHub Releases](https://github.com/EMERLADD/proot-distro-nolib/releases) 下载 `chdn` 或内容相同的 `chroot-distro-nolib`。对照 `SHA256SUMS` 校验文件，将程序放入 root shell 的 `PATH` 中由 root 管理且允许执行的目录，权限设为 `0755`。rootfs 应保存在支持 Unix 权限和符号链接的内部 Linux 文件系统中。

## 2. 快速开始

在 Android 终端执行以下命令。安装和登录时使用相同的 root 环境，确保两次读取的 `HOME` 一致。

```sh
su -c 'chdn version'
su -c 'chdn list --available'
su -c 'chdn install alpine --mirror auto'
su -c 'chdn exec alpine -- cat /etc/os-release'
su -c 'chdn login alpine'
```

输入 `exit` 返回 Android。若只想在 Linux 中查看下载文件，可以仅挂载下载目录。请先确认 root shell 能访问源目录。

```sh
su -c 'chdn login alpine --bind-ro /sdcard/Download:/downloads'
```

## 3. 发行版来源

| 来源 | 安装方式 |
| --- | --- |
| 内置发行版 | 支持 `alpine`、`ubuntu`、`debian`、`arch`。使用 `--mirror auto` 自动选择镜像站，下载指定版本的归档。 |
| 自定义 ARM64 rootfs | 用 `--archive` 读取本地文件，`--archive -` 读取标准输入，或用 `--url` 从 HTTP/HTTPS 下载。支持 `.tar`、`.tar.gz`、`.tar.xz` 和 `.tar.zst`，可用 `--sha256` 校验已知摘要。 |
| OCI / Docker | 用 `--image` 拉取镜像，可用 `--mirror` 指定仓库主机或 URL。用 `--archive` 导入本地 `docker save` 或 OCI layout 格式的 tar 包。 |

```sh
su -c 'chdn install custom --as lab --archive /data/local/tmp/rootfs.tar.xz'
su -c 'chdn install oci --as tools --image alpine:3.21'
su -c 'chdn install oci --as offline --archive /data/local/tmp/image.tar'
```

访问私有仓库时，在运行 CHDN 的环境中设置 `PDN_OCI_TOKEN`，或同时设置 `PDN_OCI_USERNAME` 和 `PDN_OCI_PASSWORD`。请确认切换到 `su` 后变量仍然生效，避免将凭据写入命令历史。

## 4. 存储与迁移

> [!WARNING]
> **与 PDN 共用 rootfs 的风险**
>
> CHDN 使用独立的 `CHDN_ROOTFS_DIR`，默认目录为 `$HOME/.local/share/chdn/rootfs`。PDN 使用 `PDN_ROOTFS_DIR`，默认目录为 `$HOME/.local/share/pdn/rootfs`。如需共用，请将 `CHDN_ROOTFS_DIR` 显式设为 PDN 存放各实例的父目录的绝对路径。切换用户前先确认路径，`su` 可能会改变 `HOME`。
>
> - **硬链接兼容性**。PRoot 的 `l2s`（`--link2symlink`）可能留下模拟硬链接的 `.l2s.*` 符号链接。内核 chroot 只按普通符号链接处理，可能导致路径失效或文件行为改变。
> - **UID 与文件归属冲突**。CHDN 创建的文件可能真正属于 `root:root`，普通 PDN 所用的 App UID 可能无法读取或修改。反过来，App UID 拥有的文件也可能拒绝 CHDN 中其他 UID 的访问。
>
> **建议分目录使用。** 迁移时先退出原实例，用 `backup` 备份，再用 `restore` 恢复到新实例。确认链接和权限正常后再清理原实例。

如需固定存储位置，请在 root shell 中设置变量，确保后续命令都使用该路径。例如，先运行 `su`，再执行以下命令。

```sh
export CHDN_ROOTFS_DIR=/data/local/chdn/rootfs
chdn install debian --mirror auto
chdn backup debian /data/local/chdn/debian.tar.gz
chdn restore debian-copy /data/local/chdn/debian.tar.gz
chdn list
```

## 5. 构建与许可

执行 `make build` 生成 `build/proot-distro-nolib/arm64/chdn`。详见[构建指南](docs/pdn-build-and-release.md)和 [rootfs 来源](docs/pdn-rootfs-sources.zh-CN.md)。

独立版 CHDN 不链接 GPL 许可的 PRoot 或 LGPL 许可的 talloc。随程序链接的第三方依赖采用宽松许可，包括 curl、Mbed TLS、libarchive、zlib、XZ Utils（0BSD）和 zstd（BSD-3-Clause）。再分发条款见 [LICENSE](LICENSE) 和各组件的许可声明。
