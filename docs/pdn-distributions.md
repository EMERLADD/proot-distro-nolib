# 发行版管理

简体中文 | [English](pdn-distributions.en.md) · [返回 README](../README.md)

## 目录

- [目录与已有 rootfs](#目录与已有-rootfs)
- [安装与下载源](#安装与下载源)
- [执行、挂载与默认配置](#执行挂载与默认配置)
- [备份与恢复](#备份与恢复)
- [指令索引](#指令索引)

## 目录与已有 rootfs

默认 Linux 存储目录为 `$HOME/.local/share/pdn/rootfs`。也可以明确指定宿主有权限访问的目录：

```sh
export PDN_ROOTFS_DIR="$HOME/linux"
pdn list --available
pdn install alpine
pdn login alpine
```

Android shell 的 `HOME` 可能是 `/`，不要照搬这个目录示例；在 shell 权限下可选择 `/data/local/tmp/pdn/linux`，同时明确设置可写的 `PROOT_TMP_DIR`。详细步骤见 [Android shell 教程](pdn-shizuku-android-shell.md)。

rootfs 需要支持 Unix 权限和符号链接的文件系统，不能直接解压到 `/sdcard`。共享存储适合放归档、备份和供 Linux 访问的文件。管理操作前先退出相应 Linux 会话。

```sh
pdn install Ubuntu
pdn install debian
pdn install arch
pdn ls
pdn login ubuntu
```

发行版名称和命令支持 ASCII 大小写。已有 rootfs 可以放到 `$PDN_ROOTFS_DIR/名字/`，也可以直接登录指定目录：

```sh
pdn login --rootfs /完整/rootfs/路径
```

## 安装与下载源

| 名称 | 固定版本 | 架构 |
| --- | --- | --- |
| Alpine | 3.24.2 | ARM64 |
| Ubuntu Base | 24.04.5 LTS | ARM64 |
| Debian slim | 13 trixie，20261005 | ARM64 |
| Arch Linux ARM | 2026.08 | ARM64 |

四个发行版均内置 `official` 源。Alpine、Ubuntu、Arch 默认先尝试国内镜像，失败后回退官方。Debian 只保留一个官方 Docker rootfs 构建入口；GitHub `/raw/` 地址重定向到同一个文件，不是独立备用源。

| 发行版 | 官方来源 |
| --- | --- |
| Alpine | [Alpine CDN](https://dl-cdn.alpinelinux.org/alpine/v3.24/releases/aarch64/) |
| Ubuntu | [Ubuntu Base](https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/) |
| Debian | [debuerreotype 官方 Docker 构建](https://github.com/debuerreotype/docker-debian-artifacts) |
| Arch | [Arch Linux ARM 官方镜像](https://fl.us.mirror.archlinuxarm.org/os/multi/) |

```sh
pdn mirrors alpine
pdn install alpine --mirror official
pdn mirrors ubuntu
pdn install ubuntu --mirror tuna
pdn install alpine --archive /路径/对应固定版本的rootfs.tar.gz
```

指定镜像后只使用该源。下载检查内置的固定文件大小和 SHA256，通过后才解压，不会自动改用未经校验的 `latest` 包。从本地归档安装内置发行版也必须匹配相应版本的校验值。具体来源和校验值见 [rootfs 来源目录](pdn-rootfs-sources.zh-CN.md)。

在线下载中断或通过 Ctrl+C / SIGTERM 取消后，保持相同 rootfs 管理目录并重复同一安装操作，会自动尝试续传。下载缓存位于所选 `PDN_ROOTFS_DIR/.pdn-downloads`，以固定 SHA256 和镜像 URL 的摘要为键；只有完全相同的镜像 URL 才会复用，切换来源不会拼接不同镜像的字节。传输错误或可处理取消保留已下载内容，普通解压暂存目录仍会清理。下载进度包含已有缓存字节。

续传使用 HTTP Range，并在追加前校验响应范围与固定总大小。服务器忽略 Range、返回错误范围或 HTTP 416 时，本次来源最多从零重新下载一次。包括完整缓存在内，所有归档均须通过完整大小和 SHA256 校验才可解压；损坏缓存会删除，成功下载的缓存在校验并复制到安装暂存目录后消费。

没有自动后台重试，暂不使用 ETag / If-Range。可用 `pdn cache list` 查询占用，使用 `pdn cache clear --yes` 清理残片。

目前没有镜像延迟测速排名。Arch 压缩包约 791 MiB，安装时请预留数 GiB 空间。Kotlin 可以通过 `pdn.install("alpine", mirror = "official")` 生成操作；它返回 `ProcessBuilder`，还需启动或交给异步任务接口。

### 导入自定义 rootfs

```sh
pdn install custom --as local --archive ./rootfs.tar
pdn install custom --as work --archive - < rootfs.tar.gz
pdn install custom --as remote --url https://example.org/rootfs.tar.xz
```

可从本地文件、标准输入（`-`）或 HTTP/HTTPS URL 导入。支持 `.tar`、`.tar.gz` 和 `.tar.xz`。可选参数 `--sha256 <hex>` 用于在解压前校验归档的 SHA256（64 位十六进制值）。

## 导入 OCI/Docker 镜像

可直接从 Docker Hub 拉取，通过 `--mirror` 指定镜像站加速，或导入本地 `docker save` 或 OCI 布局的 tar 包。按需选择一条命令，并将示例镜像站地址替换为实际地址。

```sh
pdn install oci --as alpine-hub --image alpine:3.21
pdn install oci --as alpine-fast --image alpine:3.21 --mirror https://mirror.example.org
pdn install oci --as alpine-local --archive alpine.tar
```

## 执行、挂载与默认配置

```sh
pdn exec ubuntu -- /usr/bin/id
pdn exec ubuntu -- /bin/sh -c 'echo hello; uname -r'
pdn login ubuntu --bind /sdcard:/mnt/shared
pdn config ubuntu --bind /sdcard:/mnt/shared --work-dir /root --env LANG=C.UTF-8
pdn login ubuntu
```

`--bind` / `-b` 可重复指定。Linux 修改挂载文件会直接修改宿主文件。临时挂载只对当前会话有效；`config` 保存的挂载会在后续登录与执行时自动加载。

```sh
pdn config ubuntu --show
pdn login ubuntu --no-config
pdn config ubuntu --clear
pdn login ubuntu --user root --work-dir /tmp --env EXAMPLE='two words'
```

每次 `config` 保存都会替换整套默认配置。命令行的账号、工作目录和环境变量覆盖默认值，挂载则追加。`--user` 使用 Linux 中已有的账号名或数字 UID，可带数字 GID；不会创建账号。默认 root 是 PRoot 模拟身份，不会提升 Android 的实际权限。

App 接入配置与命令执行见 [App 接入教程](android-embedding.md) 和 [AAR 接口](pdn-aar-api.md)。

## 备份与恢复

先退出该 Linux 会话，再执行：

```sh
pdn backup ubuntu /sdcard/ubuntu.tar.gz
pdn restore ubuntu-copy /sdcard/ubuntu.tar.gz
pdn login ubuntu-copy
```

备份文件必须位于源 rootfs 之外，恢复必须使用新名字；两者都不会覆盖已有目标。备份保留 Linux 文件数据及 PRoot 内部链接的迁移关系，排除宿主启动配置、临时 loader、运行时目录内容和特殊节点。换 App 后需重新设置挂载目录。

目录会补齐 owner rwx 权限，不恢复宿主所有者及 setuid/setgid。这是适合无 root 环境迁移的 rootfs 备份。归档限制、中断处理及更多参数见 [完整手册](proot-distro-nolib.zh-CN.md)。

## 指令索引

| 指令 | 用途 |
| --- | --- |
| `install` | 安装内置发行版 |
| `mirrors` | 查看 rootfs 下载源 |
| `list` / `ls` | 查看已安装系统；`--available` 查看可安装版本 |
| `login` | 交互登录，也支持 `-- COMMAND` |
| `exec` | 执行指定 Linux 命令 |
| `config` | 保存、查看、清除默认启动参数 |
| `backup` / `restore` | 备份与恢复到新名字 |
| `uninstall` / `remove` | 确认后删除系统及全部数据；`--yes` 跳过确认 |
| `version` / `help` | 查看版本、帮助 |
| `proot` | 直接使用底层 PRoot 参数 |

结构化查询支持 `list --json`、`list --available --json` 和 `mirrors 名称 --json`。GUI 可使用 AAR 的类型化查询及事件接口，无需解析供人阅读的终端文本。

## 安装别名与元数据

```sh
pdn install alpine --name ai-python --mirror official
pdn install alpine --archive /path/alpine.tar.gz --name ai-node
pdn exec ai-python -- /bin/sh -c 'echo hello'
pdn list --json
pdn backup ai-python /path/ai-python.tar.gz
pdn restore ai-restored /path/ai-python.tar.gz
```

新安装实例在 `.pdn-instance` 中保存稳定 ID 与来源信息。旧 rootfs 的 JSON `instance` 为 null，查询只读。restore 生成新的实例身份并保留可知的来源；名称已存在时拒绝覆盖。复制和重命名见下方。

## 复制与重命名

```sh
pdn clone ai-python ai-python-test
pdn rename ai-python-test workspace-python
pdn login workspace-python
```

操作前退出源实例的会话。clone 创建完整独立 rootfs、新 ID 和时间，继承备份的复制限制：需要暂存归档加目标 rootfs 空间，不复制设备、FIFO、socket、运行时目录内容和临时配置；原生硬链接按现有归档规则复制为独立文件，PRoot 的 .l2s backing 关系会迁移。保存的配置会保留，自身 rootfs 的 bind 路径会迁移，外部项目挂载仍共享。

rename 直接移动目录，保留 ID、时间与来源，迁移自身宿主绝对 symlink/.l2s 和内部 bind；不会重写普通文件内容、外部链接或环境变量中的任意路径。只改大小写允许，同名或冲突拒绝覆盖。运行中返回 operation_busy。普通失败/可处理取消回滚；rollback_failed 会保留恢复快照。SIGKILL/掉电事务恢复仍属现有局限。

## 下载缓存管理

中断的下载保存在选定 rootfs 管理目录的 `.pdn-downloads`，不包含已安装系统。查看全部或某个发行版的缓存：

```sh
pdn cache list
pdn cache list alpine
pdn cache list --json
```

清单显示残片占用字节、对应发行版与镜像、预计归档大小及更新时间。旧来源无法识别时相关字段为 `null`；占用字节不代表内容已通过校验。按发行版筛选只包含能够识别为该发行版的残片。

```sh
pdn cache clear alpine --yes
pdn cache clear --yes
```

清理需要显式确认，只删除 PDN 格式的普通下载缓存文件，不删除已安装 rootfs、项目文件或其他缓存目录。清理后再次安装会重新下载。安装正在运行或操作锁被占用时返回 `operation_busy`；等待结束后重试。可疑软链接、非普通文件和多硬链接缓存会被拒绝，不会递归清理未知内容。


## 通过标准流导入与导出

路径参数 `-` 表示标准流：安装／恢复读取 stdin，备份把 gzip 归档写入 stdout，不混入提示文字。

```sh
pdn install alpine --name workspace --archive - < alpine-rootfs.tar.gz
pdn restore workspace-copy - < backup.tar.gz
pdn backup workspace - > backup.tar.gz.part && mv backup.tar.gz.part backup.tar.gz
```

也可通过管道传递归档。自定义 rootfs 可用 `pdn install custom --as work --archive -` 导入。流输出不能回滚：失败时删除不完整的输出文件，管道脚本还应检查各进程退出码。原来的文件路径接口保持不覆盖既有备份的行为；Shell 重定向本身会创建或截断目标文件。备份 stdout 不应直接输出到交互终端。Android 系统选择器接入见 [AAR API](pdn-aar-api.md)。


## 中断安装检查与清理

```sh
pdn recovery list
pdn recovery list --json
pdn recovery clear 0123456789abcdef0123456789abcdef --yes
pdn recovery clear --yes
```

先查询，再使用清单中的 ID 清理单个条目；不传 ID 时只清理能够确认已中断的安装、restore 或 clone 暂存。清理不会继续解包或自动修复 Linux，也不会删除已发布 rootfs、项目目录或 `.pdn-downloads` 续传缓存。重复安装仍可复用下载缓存。

新安装使用随机 128 位 UUID（32 位小写十六进制）、PID、进程启动时钟计数及可用的 boot ID 标识任务，并持久保存目标和阶段。查询结果为 `interrupted`、`active` 或 `unknown`，附带判断原因。PID 相同而启动时间不同视为 PID 被复用；boot ID 不同表示来自上一次系统启动。原进程已经不存在时也可确认安装中断，但不单凭 `/proc` 的不存在报错判断：会用不发送信号的 `kill(pid, 0)` 再检查，活跃或权限不足时保留。身份信息或 `/proc` 读取不足、旧版本无记录、记录损坏或目录归属不明时保守报告 unknown，不自动删除。

检查和清理均持有安装锁；安装、备份、clone/rename 或其他清理占用锁时返回 `operation_busy`。清理还检查暂存 rootfs 的会话锁：使用中的系统不得清理。删除不跟随符号链接，不跨挂载点，先检查所有选中目录，再进行删除；存储失败或取消仍可能留下部分暂存，按错误建议重新检查。此接口不会绕过宿主权限，挂载身份无法确认时拒绝删除。

旧安装暂存仅列出供检查。旧版 `.pdn-restore-*` 和 `.pdn-clone-*` 缺少恢复记录，不会列出或清理。rename 中断事务与 AAR 文档暂存恢复仍未实现，已发布系统的掉电损坏也不在修复范围。关闭或无法读取 boot ID 时，只有其他证据能够确认原进程不存在或身份不同才允许清理；无法确认时保留。
