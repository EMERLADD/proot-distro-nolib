# chroot-distro-nolib

简体中文 | [English](CHDN.en.md) · [← 返回免 root 版 PDN](README.md)

**在已获取 root 权限的 ARM64 Android 设备上运行 Linux。** `chdn` 是独立的 Linux 发行版管理与运行工具。通过内核 `chroot` 运行 Alpine、Ubuntu、Debian 或 Arch，无需 Termux、PRoot 或 talloc。

[![下载 ARM64](https://img.shields.io/badge/Download-Android_ARM64-238636?style=for-the-badge)](https://github.com/EMERLADD/proot-distro-nolib/releases)
[![快速开始](https://img.shields.io/badge/%E5%BF%AB%E9%80%9F%E5%BC%80%E5%A7%8B-0969da?style=for-the-badge)](#2-快速开始)

## 目录

[认识 CHDN](#0-认识-chdn) · [运行要求](#1-运行要求与下载) · [快速开始](#2-快速开始) · [发行版来源](#3-发行版来源) · [存储与迁移](#4-存储与迁移) · [Android SDK](#android-sdk) · [构建与许可](#5-构建与许可)

## 0. 认识 CHDN

- **接近原生的系统调用速度**。Linux 程序直接调用 Android 内核，省去 PRoot 逐次跟踪系统调用的开销。
- **独立挂载命名空间**。每个会话通过 `unshare(CLONE_NEWNS)` 创建命名空间，再用 `MS_REC | MS_PRIVATE` 将整棵挂载树设为私有。命名空间内最后一个进程退出后，挂载自动消失，避免清理 rootfs 时因会话挂载残留而递归误删 `/sdcard`。
- **内核强制只读**。用 `--bind-ro` 只读访问宿主目录。使用可写的 `--bind` 时，Linux 中的命令可以直接修改或删除宿主文件。访问共享存储时建议使用只读挂载。
- **Android 网络权限**。用 `--user` 指定非零 UID 时，CHDN 会添加 `AID_INET`（3003）和 `AID_NET_RAW`（3004）两个附加组。

### 默认隔离与权限边界

`chdn login` 和 `chdn exec` 默认启用加固。每个会话都有独立的最小化 `/dev`，提供常用字符设备、终端和共享内存，隐藏 `/dev/block`。`/sys` 以只读方式挂载。CHDN 从能力边界集和进程能力集中移除危险权限，即使是来宾 root 也无法直接调用 `chroot` 或 `mount` 逃逸。加固失败时，会话启动中止。

**只运行可信的系统镜像和命令。** 多数 Android 内核未启用 `CONFIG_PID_NS`。CHDN 与宿主共享 PID 和网络命名空间，无法作为隔离恶意 root 代码的安全沙箱。日常任务建议用 `chdn login alpine --user 1000:1000` 降低权限。

只有在可信任务确实需要原始设备、可写的 `/sys` 或完整的宿主 root 能力时，才使用 `chdn login alpine --danger` 或 `chdn exec alpine --danger -- COMMAND`。该选项仅对本次调用生效，无法用 `config` 保存。Android SDK 默认加固，`config.withDanger(true)` 返回关闭加固的新配置。

## 1. 运行要求与下载

需要 ARM64 Android 设备，可通过 Magisk、KernelSU 或 APatch 使用 `su`。内核和 SELinux 策略须允许创建挂载命名空间、执行挂载和 chroot。

从 [GitHub Releases](https://github.com/EMERLADD/proot-distro-nolib/releases) 下载 `chdn` 或内容相同的 `chroot-distro-nolib`。对照 `SHA256SUMS` 校验文件，将程序放入 当前终端的 `PATH` 中由 root 管理且允许执行的目录，权限设为 `0755`。rootfs 应保存在支持 Unix 权限和符号链接的内部 Linux 文件系统中。

## 2. 快速开始

在 Termux 或 Android 终端直接运行以下命令。管理实例、列出已安装实例或进入 Linux 时，CHDN 会自动调用 `su`，请在 root 管理器中授权。查看帮助、版本、`mirrors` 和 `list --available` 无需 root。

CHDN 在提权前确定 `CHDN_ROOTFS_DIR`，默认使用调用者的 `$HOME/.local/share/chdn/rootfs`。如果终端没有设置 `HOME`，请导出绝对路径 `CHDN_ROOTFS_DIR`。若之前在 root shell 中安装过实例，可将该变量指向原存储目录。可用 `CHDN_SU_BIN` 指定可信的 `su` 绝对路径。设置 `CHDN_NO_AUTO_SU=1` 或 `CHDN_AUTO_SU=0` 可关闭自动提权，此时需要 root 的命令须在 root 环境中运行。

```sh
chdn version
chdn list --available
chdn install alpine
chdn exec alpine -- cat /etc/os-release
chdn login alpine
```

输入 `exit` 返回 Android。若只想在 Linux 中查看下载文件，可以仅挂载下载目录。请先确认 root shell 能访问源目录。

```sh
chdn login alpine --bind-ro /sdcard/Download:/downloads
```

## 3. 发行版来源

| 来源 | 安装方式 |
| --- | --- |
| 内置发行版 | 支持 `alpine`、`ubuntu`、`debian`、`arch`。使用 `--mirror auto` 自动选择镜像站，下载指定版本的归档。 |
| 自定义 ARM64 rootfs | 用 `--archive` 读取本地文件，`--archive -` 读取标准输入，或用 `--url` 从 HTTP/HTTPS 下载。支持 `.tar`、`.tar.gz`、`.tar.xz` 和 `.tar.zst`，可用 `--sha256` 校验已知摘要。 |
| OCI / Docker | 用 `--image` 拉取镜像，可用 `--mirror` 指定仓库主机或 URL。用 `--archive` 导入本地 `docker save` 或 OCI layout 格式的 tar 包。 |

```sh
chdn install custom --as lab --archive /data/local/tmp/rootfs.tar.xz
chdn install oci --as tools --image alpine:3.21
chdn install oci --as offline --archive /data/local/tmp/image.tar
```

访问私有仓库时，在运行 CHDN 的环境中设置 `PDN_OCI_TOKEN`，或同时设置 `PDN_OCI_USERNAME` 和 `PDN_OCI_PASSWORD`。自动提权时，这些值会出现在 `su -c` 命令中，root 管理器可能记录该命令。使用敏感凭据时，建议进入可信的 root shell 后再设置凭据并运行 CHDN。

## 4. 存储与迁移

### 从 pdn（PRoot）迁移到 chdn（chroot）

先退出源实例。用 PDN 所属用户执行 `pdn backup <name> <archive>`，再由 CHDN 自动提权，在独立的 CHDN 存储目录执行 `chdn restore <name> <archive|-> --from-pdn`。目标实例名需未被占用。以下两种方式任选其一，使用文件时请选择双方都能访问的路径。

```sh
pdn backup alpine /data/local/tmp/alpine.tar.gz
chdn restore alpine /data/local/tmp/alpine.tar.gz --from-pdn
```

```sh
pdn backup alpine - | chdn restore alpine - --from-pdn
```

恢复时，`--from-pdn` 在解包目录内校验后备文件路径，将指向 `.l2s.*` 或 `.proot.l2s.*` 的符号链接还原为真正的硬链接，并清理多余的后备文件。原 PDN 实例保持不变。可用 `chdn exec alpine -- cat /etc/os-release` 检查新实例。

> [!WARNING]
> **与 PDN 共用 rootfs 的风险**
>
> CHDN 使用独立的 `CHDN_ROOTFS_DIR`，默认目录为 `$HOME/.local/share/chdn/rootfs`。PDN 使用 `PDN_ROOTFS_DIR`，默认目录为 `$HOME/.local/share/pdn/rootfs`。如需共用，请将 `CHDN_ROOTFS_DIR` 显式设为 PDN 存放各实例的父目录的绝对路径。
>
> - **硬链接兼容性**。PRoot 的 `l2s`（`--link2symlink`）可能留下模拟硬链接的 `.l2s.*` 符号链接。内核 chroot 只按普通符号链接处理，可能导致路径失效或文件行为改变。
> - **UID 与文件归属冲突**。CHDN 创建的文件可能真正属于 `root:root`，普通 PDN 所用的 App UID 可能无法读取或修改。反过来，App UID 拥有的文件也可能拒绝 CHDN 中其他 UID 的访问。
>
> **建议分目录使用。** 迁移时先退出原实例，用 `backup` 备份，再用 `restore` 恢复到新实例。确认链接和权限正常后再清理原实例。

如需固定存储位置，请在当前终端导出变量，后续命令将使用该路径。

```sh
export CHDN_ROOTFS_DIR=/data/local/chdn/rootfs
chdn install debian --mirror auto
chdn backup debian /data/local/chdn/debian.tar.gz
chdn restore debian-copy /data/local/chdn/debian.tar.gz
chdn list
```

## Android SDK

**进程所属与隔离** · SDK 通过 `su` 将 `libchdn.so` 作为独立的 root 进程启动，宿主 App 保留原 UID。只有 PTY 桥 `libchdnptyjni.so` 通过 JNI 加载。详见[进程所属与隔离机制](README.md#进程所属与隔离机制)。

`io.github.emerladd:chdn-engine:1.3.0`（包名 `id.or.oo.chdn.engine`）完全独立于 `pdn-engine`。ARM64 AAR 仅包含 `libchdn.so` 和 `libchdnptyjni.so` 两个原生文件，无需 PRoot 或 talloc。应用可以同时集成两个 SDK，原生库文件名互不冲突。

适用于已获取 root 权限的 Android 9 及以上设备。可引入对应的 `chdn-engine-1.3.0.aar` 和 Kotlin 标准库，或在仓库提供该版本后使用上述 Maven 坐标。在应用中设置 `android.packaging.jniLibs.useLegacyPackaging = true` 以解压可执行文件。实现 `ChdnHost` 时，`nativeLibDir` 取 `File(context.applicationInfo.nativeLibraryDir)`，另提供应用私有的 `prefixDir`、`homeDir`、`cacheDir` 和应用包名 `packageName`。若 su 路径与默认的 `/system/bin/su` 不同，请覆盖 `suBinary`。

示例假设已在 SDK 存储目录安装 Alpine。请在工作线程运行，传入已有目录 `work`（读写）和 `data`（只读）。用 `catalog.installed()` 列出实例，或用 `documents.backup("alpine", output, events)` 备份到输出流。使用完毕后关闭终端会话。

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

### 导入 PDN 备份

文件方式可在 Kotlin 中调用 `ChdnOperations(runtime).run(runtime.migrateFromPdnArchive("lab", archive), events)`。管道方式先启动 `runtime.migrateFromPdnStdin("lab")` 返回的 ProcessBuilder，并发读取标准输出和错误输出，将备份写入子进程标准输入，写完关闭输入并检查退出码。对于 Android 文档，`documents.migrateFromPdn("lab", resolver, uri, events)` 会处理流并返回 `ChdnResult`，也可将 `resolver, uri` 换成一个 `InputStream` 或 `ParcelFileDescriptor`。三种方式均自动应用 `--from-pdn`。

## 5. 构建与许可

执行 `make build` 生成 `build/proot-distro-nolib/arm64/chdn`。详见[构建指南](docs/pdn-build-and-release.md)和 [rootfs 来源](docs/pdn-rootfs-sources.zh-CN.md)。

独立版 CHDN 不链接 GPL 许可的 PRoot 或 LGPL 许可的 talloc。随程序链接的第三方依赖采用宽松许可，包括 curl、Mbed TLS、libarchive、zlib、XZ Utils（0BSD）和 zstd（BSD-3-Clause）。再分发条款见 [LICENSE](LICENSE) 和各组件的许可声明。
