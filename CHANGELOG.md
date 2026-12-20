# proot-distro-nolib 更新记录

简体中文 | [English](CHANGELOG.en.md) · [返回 README](README.md)

## v1.3.0 — 2026-12-21

- 新增独立 Android SDK `android/chdn-engine`（`io.github.emerladd:chdn-engine`，包名 `id.or.oo.chdn.engine`）。无需 PRoot 或 talloc，`libchdnptyjni.so` 可与 PDN 的 JNI 库共存。通过 `CHDN_EVENT_OWNER_UID` 将 root 进程生成的事件文件交给应用 UID。
- 用 `chdn restore <name> <archive|-> --from-pdn`、`ChdnRuntime.migrateFromPdn*` 或 `ChdnDocuments.migrateFromPdn` 显式从 PRoot 迁移到 chroot，将指向 `.l2s.*` 和 `.proot.l2s.*` 的符号链接还原为硬链接。
- `chdn` 自动通过 `su` 提权，保留 `CHDN_ROOTFS_DIR`、TTY 和标准输入管道，并防止递归提权。设置 `CHDN_NO_AUTO_SU=1` 可关闭自动提权。
- 默认在 `/dev` 挂载最小化的 tmpfs，隐藏 `/dev/block`，只读挂载 `/sys`，并削减 Linux 权能以阻止通过 `chroot` 或 `mount` 逃逸。可用 `--danger` 或 `ChdnConfiguration.withDanger(true)` 关闭这些限制。
- CI 和发布流程现打包 `chdn-engine-1.3.0.aar`，同步更新中英文 README 和 CHDN 指南。

## v1.2.0 — 2026-12-21

新增独立的 **`chdn`（`chroot-distro-nolib`）**，供 root 用户运行 Linux，无需 PRoot 或 talloc。`CHDN_ROOTFS_DIR` 默认与 PDN 分开。使用 `unshare(CLONE_NEWNS)` 和 `MS_REC | MS_PRIVATE` 隔离挂载，命名空间销毁时自动清理。内核强制执行 `--bind-ro` 只读限制。切换到非零 UID 时加入 Android 网络组 `AID_INET`（3003）和 `AID_NET_RAW`（3004）。详见[中文指南](CHDN.md)和[英文指南](CHDN.en.md)。

静态链接仅含解压功能的 **`libzstd`**（zstd 1.5.7，BSD-3-Clause），自定义 rootfs 导入、备份恢复和 OCI 镜像层均支持 `.tar.zst`。

私有 OCI 仓库支持 Basic 和 Bearer 认证质询。可设置 `PDN_OCI_USERNAME` 和 `PDN_OCI_PASSWORD`，或直接提供 `PDN_OCI_TOKEN`。凭据不写入磁盘或日志。

`--mirror auto` 使用 `curl_multi` 并发发送 HTTPS HEAD 请求，所有镜像源共享 2.5 秒探测时限。优先使用最先响应成功的源，探测或下载失败时自动回退。

## v1.1.0 — 2026-12-21

使用 `pdn install oci --as <name> --image <ref> [--mirror <host|url>]` 从 Registry v2 拉取 OCI/Docker 镜像，或使用 `pdn install oci --as <name> --archive <path|->` 从文件或标准输入导入 `docker save` 或 OCI 布局归档。

拉取时从多架构索引中选择 `linux/arm64`，自动获取 Bearer 令牌，跨源重定向时不转发凭据。PDN 预先检查 OCI 清单，拒绝声明使用 zstd 的镜像，并逐层校验 OCI 镜像的 SHA-256 摘要。每层分两遍解包，先处理 `.wh.<name>` 和 `.wh..wh..opq`，再写入本层文件。`pdn recovery` 可清理崩溃后残留的临时文件。

Android SDK 新增 `PdnRuntime.installOciImage`、`installOciArchive`、`installOciFromStdin` 和 `PdnDocuments.installOci` 重载。`PdnCatalog` 支持 `distro="oci"`。

## v1.0.1 — 2026-12-21

支持通过 `pdn install custom --as <name> (--archive <path|-> | --url <http(s)://...>) [--sha256 <hex>]` 从本地文件、标准输入或 URL 导入自定义 rootfs。Android SDK 新增 `PdnRuntime.installCustom*` 和 `PdnDocuments.installCustom`。静态链接 `liblzma`（XZ Utils 5.8.5），在 `.tar`、`.tar.gz` 基础上增加 `.tar.xz` 支持。

Android 14 及以上优先使用 Conscrypt CA 证书库。修复嵌套 BusyBox/toybox 分派绕过执行规则的问题，用 `lstat` 检查 `.pdn-tmp`。`/dev/full` 支持 flags 为零的 `preadv2`、`pwritev2`，并正确处理 ARM64 带标签指针。`restore` 和 `clone` 中断后可恢复暂存目录。

修复排队中的 `PdnTask` 取消后等待卡住的问题。`PdnTerminalSession.close()` 使用统一的单调时钟截止时间。`ptyjni` 隔离子进程的文件描述符和信号状态，向整个进程组发送信号。

AAR 内置供应用使用的 R8 规则，CI 打包 Release AAR，源码包排除旧版 `jniLibs` 二进制文件。

## v1.0.0 — 2026-10-13

首个正式版，整合免 root Linux 发行版管理、原始 ELF、AAR 和直接 `.so` 接入，保留完整 PTY 终端及 Java/Kotlin API。

增加可选执行规则：按程序路径或 Linux 命令名禁止启动、限制精确启动目录，覆盖被追踪子进程和已识别的 BusyBox/toybox 分派。拒绝事件提供程序、命令、目录、原因和次数；默认不启用，不作为不可信代码的安全沙箱。

原始 Android shell、AAR 与直接 `.so` 的 Debug / R8 Release 接入已验证，包含文件保留／删除对照、apk 目录限制及终端交互。

## v0.6.18 — 2026-10-12

增加普通任务 stdin 接口：`startInteractive()`、UTF-8／二进制 `writeStdin()`、有序 EOF 的 `closeStdin()` 与 `isStdinOpen()`。输入在后台发送，有界缓冲提供明确的错误分类；退出、取消和超时清理管道。默认任务关闭 stdin 的行为及完整 PTY 功能保持一致。

## v0.6.17 — 2026-10-12

增加中断安装的检查与显式清理：持久记录 UUID、PID、启动时间与 boot ID，检查安装／会话锁，保留未知条目、已安装系统和下载缓存。提供 Java/Kotlin 结构化查询及清理接口，示例 App 增加检查、清理按钮。

## v0.6.16 — 2026-10-11

增加 AAR 文档 URI、FD 与流接入，支持选取压缩包安装／恢复和导出备份；Shell 安装／恢复支持 stdin，备份支持二进制 stdout。

## v0.6.15 — 2026-10-11

增加下载缓存查询与清理，可按发行版筛选并查看占用；提供 Java/Kotlin 结构化查询与清理方法，清理遵守安装锁，不删除已安装系统。

## v0.6.14 — 2026-10-11

在线安装支持断点续传；下载中断后重复安装即可复用缓存，仍执行完整 SHA256 校验。修复 HTTPS 代理续传和错误残片处理。

## v0.6.13 — 2026-10-10

增加实例复制与重命名，以及 Java/Kotlin 同名接口；保留或更新实例身份，并迁移实例内链接和保存的挂载。

## v0.6.12 — 2026-10-10

增加安装别名与实例元数据，可将同一发行版安装为多个独立环境。

## v0.6.11 — 2026-10-10

增加可选 Linux /dev/full 兼容功能。

## v0.6.10 — 2026-10-10

修复受 Android 限制的访问检查与重命名调用兼容性，不再丢弃调用标志。

## v0.6.9 — 2026-10-10

修复普通 Android App 中 GNU tar 解压失败的问题；提供两种接入方式的独立测试 App。

## v0.6.6 — 2026-10-09

AAR 仅保留 PDN、loader 和 PTY JNI，完整保留终端功能；lite 为标准包的相同内容别名。统一版本显示。

## v0.6.5 — 2026-10-09

AAR 增加配置、异步任务、取消、超时、独立终端以及发行版和来源查询。

## v0.6.4 — 2026-10-09

细分 PRoot、loader 和 Linux 命令的启动错误，提供 Java/Kotlin 处理接口。

## v0.6.3 — 2026-10-08

增加目录、网络、存储和归档错误分类与处理建议。

## v0.6.2 — 2026-10-08

增加独立 JSONL 事件通道与 Java 事件、进度、结果接口。

## v0.6.1 — 2026-10-08

增加 Kotlin 发行版管理与执行封装、Alpine 图形软件管理；Debian 下载源只保留一个官方入口。

## v0.6.0 — 2026-10-06

增加账号、工作目录、环境配置、备份和恢复。

## v0.5.0 — 2026-10-06

增加 exec 命令及重复 bind 挂载。

## v0.4.1 — 2026-10-06

修复 Android 附加组导致 Linux 登录出现未知组名警告。

## v0.4.0 — 2026-10-06

增加 Ubuntu、Debian 和 Arch Linux ARM 安装与下载来源。

## v0.3.2 — 2026-10-06

增加发行版卸载和删除确认。

## v0.3.1 — 2026-10-06

增加 Alpine 国内外来源、来源选择和失败回退。

## v0.3.0 — 2026-10-06

增加 Alpine ARM64 在线及离线安装、大小和 SHA256 校验。
