# PDN 原生 CLI 手册

简体中文 | [English](proot-distro-nolib.md) · [返回 README](../README.md)

PDN 将发行版管理与 PRoot 引擎集成到同一个 ARM64 Android ELF 中，基于 PRoot 5.4.0-pr。运行时不要求宿主提供 Python、Bash、BusyBox、curl 或 tar；依赖 Android 系统的 libc/libdl。宿主目录和 loader 路径由调用方提供，不推导固定 App 包名。

`pdn` 和 `proot-distro-nolib` 是相同字节的程序，入口名称决定默认帮助与兼容行为。使用管理命令时推荐 `pdn`；底层引擎参数通过 `pdn proot` 传入。

## 目录

- [命令索引](#命令索引)
- [通过标准流导入与导出](#通过标准流导入与导出)
- [目录与初始化](#目录与初始化)
- [安装与下载来源](#安装与下载来源)
- [实例名称与元数据](#实例名称与元数据)
- [登录和执行命令](#登录和执行命令)
- [挂载、环境与用户](#挂载环境与用户)
- [保存默认配置](#保存默认配置)
- [复制与重命名](#复制与重命名)
- [备份与恢复](#备份与恢复)
- [删除实例](#删除实例)
- [退出码与事件](#退出码与事件)
- [底层引擎与兼容功能](#底层引擎与兼容功能)
- [构建与产物](#构建与产物)

## 命令索引

| 命令 | 用途 |
| --- | --- |
| `pdn install DISTRO [--name INSTANCE] [--mirror NAME \| --archive PATH]` | 安装固定来源的发行版，可指定实例名称 |
| `pdn mirrors [DISTRO] [--json]` | 查询下载来源及固定顺序 |
| `pdn list --available [--json]` | 查询内置发行版 |
| `pdn list [--json]` / `pdn ls` | 查询本地实例与元数据 |
| `pdn login NAME\|--rootfs PATH [OPTIONS] [-- COMMAND ARG...]` | 交互登录或执行明确命令 |
| `pdn exec NAME\|--rootfs PATH [OPTIONS] -- COMMAND ARG...` | 执行明确命令，必须有 `--` |
| `pdn config NAME\|--rootfs PATH [OPTIONS]` | 查询、替换或清除默认配置 |
| `pdn clone SOURCE TARGET` | 复制为独立实例 |
| `pdn rename SOURCE TARGET` | 重命名实例并迁移自身路径 |
| `pdn backup NAME FILE.tar.gz` | 备份到新归档 |
| `pdn restore NAME FILE.tar.gz` | 离线恢复为新实例 |
| `pdn uninstall NAME [--yes\|-y]` / `pdn remove` | 删除整个实例 |
| `pdn version` / `pdn --version` | 查看 PDN 及基础引擎版本（也支持 `-V`、`--about`） |
| `pdn help` / `pdn --help` | 查看管理帮助 |
| `pdn proot [PROOT OPTIONS...]` | 调用底层引擎 |

命令、选项与实例名称的匹配忽略 ASCII 大小写；路径、用户名称、环境键值和 guest 命令参数保留大小写。`--` 后的内容按参数数组传递，不会自动解释为 shell 表达式。

## 目录与初始化

```sh
export PDN_ROOTFS_DIR=/data/local/tmp/pdn/linux
export PROOT_TMP_DIR=/data/local/tmp/pdn/tmp
mkdir -p "$PROOT_TMP_DIR"
pdn install alpine
pdn login alpine
```

这个示例适用于有权写入 `/data/local/tmp` 的 Android shell。普通 App 应使用自己的私有目录，不能凭这个路径示例获得 shell 权限。rootfs 所在文件系统须支持 Unix 权限与符号链接，不能直接解压到 `/sdcard`。

| 环境变量 | 作用 |
| --- | --- |
| `PDN_ROOTFS_DIR` | 实例的父目录；未设置时为 `$HOME/.local/share/pdn/rootfs` |
| `PROOT_TMP_DIR` | loader 临时目录，优先于 `TMPDIR` |
| `TMPDIR` | 未提供非空 `PROOT_TMP_DIR` 时使用的临时目录 |
| `PROOT_LOADER` | 可选的外部 loader 路径；App 接入通常由宿主指定 |
| `PDN_CA_BUNDLE` | 可选的 PEM 证书信任文件 |

当前工作目录不会自动成为 rootfs 目录。Android shell 的 `HOME` 可能为 `/`，此时默认目录可能不可写，应显式指定 `PDN_ROOTFS_DIR`。安装会创建父目录，不要预先创建目标 `linux/alpine`，已有目标会被拒绝。

显式提供的临时目录必须事先存在，并有写入和目录搜索权限；登录不会替你创建这些显式路径。两种临时目录变量都未设置时，管理器在所选 rootfs 内创建权限为 0700 的 `.pdn-tmp`。目录错误报告所选路径、来源、系统错误、errno 和相应建议，不会静默换到其他目录。

## 安装与下载来源

```sh
pdn list --available --json
pdn mirrors alpine
pdn install alpine
pdn install ubuntu --mirror official
pdn install alpine --archive /sdcard/alpine-minirootfs-3.24.2-aarch64.tar.gz
```

| 发行版 | 固定起点 | 压缩大小 | 回退顺序 |
| --- | --- | --- | --- |
| Alpine | 3.24.2 | 3.8 MiB | tuna、ustc、nju、official、dotsrc |
| Ubuntu Base | 24.04.5 LTS，noble | 28.5 MiB | tuna、ustc、official |
| Debian slim | 13 trixie，20261005 | 28.8 MiB | official |
| Arch Linux ARM | 2026.08 | 790.9 MiB | tuna、ustc、nju、official |

准确字节数、SHA256 和上游身份见[中文 rootfs 来源](pdn-rootfs-sources.zh-CN.md)。Arch 解压后约 2 GiB，应为下载、rootfs 和更新预留数 GiB 空间。

未指定来源时，网络、HTTP、大小或 SHA256 错误会使程序尝试下一个来源，各来源使用独立缓存。指定 `--mirror` 时只试该来源；取消操作不会触发回退。没有自动测速。

在线下载中断或通过 Ctrl+C / SIGTERM 取消后，保持相同 rootfs 管理目录并重复同一安装操作，会自动尝试续传。下载缓存位于所选 `PDN_ROOTFS_DIR/.pdn-downloads`，以固定 SHA256 和镜像 URL 的摘要为键；只有完全相同的镜像 URL 才会复用，切换来源不会拼接不同镜像的字节。传输错误或可处理取消保留已下载内容，普通解压暂存目录仍会清理。下载进度包含已有缓存字节。

续传使用 HTTP Range，并在追加前校验响应范围与固定总大小。服务器忽略 Range、返回错误范围或 HTTP 416 时，本次来源最多从零重新下载一次。包括完整缓存在内，所有归档均须通过完整大小和 SHA256 校验才可解压；损坏缓存会删除，成功下载的缓存在校验并复制到安装暂存目录后消费。

没有自动后台重试，暂不使用 ETag / If-Range。可用 `pdn cache list` 查询占用，使用 `pdn cache clear --yes` 清理残片。

连接超时为 8 秒，连续 30 秒低于 1 KiB/s 会停止传输；总传输上限为 Alpine 90 秒、Ubuntu/Debian 10 分钟、Arch 30 分钟。安装内置发行版时，`--archive` 先复制到暂存目录再核验，必须匹配固定归档，不能与 `--mirror` 同时使用。

安装配置 DNS 为 223.5.5.5 与 1.1.1.1。Alpine/Ubuntu 的软件仓库跟随成功镜像，离线安装采用第一个来源的设置；Debian 使用官方与 security 仓库，并去掉容器专用 `docker-clean` 钩子。Ubuntu/Debian 缺少 CA bundle 时从 Android 证书或 `PDN_CA_BUNDLE` 初始化，并为 PRoot 配置 apt。包签名校验保持启用。

Arch 设置 pacman 镜像顺序，关闭 PRoot 内不可用的 pacman 文件系统/syscall 沙箱机制，并在暂存 rootfs 内执行密钥初始化；无需宿主 Bash 或 GnuPG。路径过长时可指定较短的私有 `PROOT_TMP_DIR`。系统升级用 `pacman -Syu`，固定归档只是滚动发行版的安装起点。

安装先写隐藏暂存目录，配置完成后以不覆盖方式发布。已有文件、目录、软链接和大小写变体都不会被替换。普通失败、Ctrl-C 和 SIGTERM 清理暂存目录；SIGKILL 或断电可能留下隐藏目录，使用 `pdn recovery list` 检查并显式清理。

解压拒绝绝对路径、目录逃逸、通过软链接写入以及设备/FIFO 条目。硬链接转换为相对软链接别名；保留普通权限和 sticky bit，确保目录所有者 rwx，去掉 setuid/setgid，不恢复宿主所有权。解压数据上限为 Alpine 512 MiB、Ubuntu/Debian 1 GiB、Arch 4 GiB，并限制条目与单文件大小。

下载启用 HTTPS 证书与主机名校验，默认使用 Android `/system/etc/security/cacerts`；代理环境按 libcurl 规则处理。VPN 或 Android 系统代理不等于自动提供 Linux 内的代理环境，参见[常见问题](pdn-faq.md)。

### 导入自定义 rootfs

```text
pdn install custom --as <name> --archive <path|-> [--sha256 <hex>]
pdn install custom --as <name> --url <http(s)://...> [--sha256 <hex>]
```

可从本地文件、标准输入（`--archive -`）或 HTTP/HTTPS URL 导入。PDN 仅补齐缺失的 DNS 配置和 CA 证书包，保留已有文件和软件源设置。支持 `.tar`、`.tar.gz`、`.tar.xz` 和 `.tar.zst`。可选参数 `--sha256 <hex>` 用于在解压前校验归档的 SHA256（64 位十六进制值）。

### 导入 OCI/Docker 镜像

```text
pdn install oci --as <name> --image <ref> [--mirror <host|url>]
pdn install oci --as <name> --archive <path|->
```

用 `--image` 从 Registry v2 拉取镜像（如 `alpine:3.21`），可用 `--mirror` 指定镜像站主机名或 URL。PDN 自动处理 Bearer 令牌认证，并从多架构索引中选择 `linux/arm64`。用 `--archive` 可从本地文件或标准输入（`-`）读取 `docker save` 或 OCI 布局的 tar 包。

PDN 从底层到顶层依次应用镜像层，支持 `.tar`、`.tar.gz`、`.tar.xz` 和 `.tar.zst`。白化标记（whiteout）`.wh.<name>` 删除下层的同名条目，`.wh..wh..opq` 隐藏该目录中来自下层的所有条目。两种标记均保留当前层的条目。

PDN 仅补齐缺失的 DNS 配置和 CA 证书包，保留已有文件和软件源设置。

## 实例名称与元数据

```sh
pdn install alpine --name ai-python
pdn install alpine --name ai-tools
pdn list --json
```

新名称最多 128 个 ASCII 字符，首字符须为字母、数字或下划线，其后还允许点和短横线；不能使用路径或以点开头。目标名称冲突不区分大小写。旧实例查找兼容原有名称规则；如果多个目录只在大小写上不同，应使用 `--rootfs` 明确选择。

每个直接子目录是一份 rootfs，不需要注册或复制。登录也支持指向现有 rootfs 的软链接，管理迁移与删除则要求真实目录。`list` 只查询本地目录，不下载或验证整份 Linux。

新实例保存稳定 ID、名称、发行版、版本、架构、来源、摘要和创建时间。旧 rootfs 的 JSON 查询可返回 `instance: null`，查询不会自动改写它。备份恢复与 clone 创建新身份，rename 保留身份。

## 登录和执行命令

```sh
pdn login ubuntu
pdn login --rootfs '/私有目录/another rootfs'
pdn login ubuntu -- /usr/bin/id
pdn exec alpine -- /bin/sh -c 'apk update && apk add curl'
pdn exec alpine -- /bin/sh -c 'printf "%s\n" "two words"; id'
```

交互登录优先选择可执行的 guest `/bin/bash`，否则使用 `/bin/sh`；通常进入 HOME，失败时回退 `/`。明确命令默认从 `/` 开始，经 guest `/bin/sh` 和 `exec "$@"` 保留参数边界。`exec` 必须提供 `-- COMMAND ARG...`，不会退回交互 shell。需要管道、重定向或 `&&` 时明确使用 `/bin/sh -c`。

默认启用 fake root、link2symlink、`-L` 兼容，绑定 `/dev`、`/proc`、`/sys`，模拟内核版本 `6.17.0-pr`。fake root 不会获得 Android 真 root。标准输入输出和 guest 状态保留；主命令结束时清理后台 guest 子进程。

guest 必须有自己的 shell、库和常规目录。登录既有 rootfs 不会自动改写 DNS、账户或包管理配置。guest 的 HOME/USER/LOGNAME/PATH/SHELL/TMPDIR 由启动器设置，宿主 LD_PRELOAD、LD_LIBRARY_PATH、ENV、BASH_ENV 被移除；其他变量可继承，这不是安全隔离边界。

## 挂载、环境与用户

```sh
pdn login ubuntu --bind /sdcard:/mnt/shared
pdn exec ubuntu -b '/sdcard/My Files:/mnt/shared' -- /bin/ls /mnt/shared
pdn exec ubuntu --env EXAMPLE='two words' --work-dir /tmp -- /usr/bin/env
pdn login ubuntu --user root
```

| 选项 | 含义 |
| --- | --- |
| `--bind` / `-b HOST[:GUEST]` | 可重复；宿主须为可访问的已有文件或目录 |
| `--env` / `-e KEY=VALUE` | 可重复；保留原值，同一键最后一次赋值生效 |
| `--user` / `-u USER[:GID]` | guest 用户名或数字 UID，可附数字 GID |
| `--work-dir` / `-w /PATH` | guest 内的绝对起始目录 |
| `--no-config` | login/exec 忽略保存的配置 |

相对宿主路径按调用者的当前目录解析并规范化。guest 目标须为绝对路径，省略时使用规范化宿主路径；包含空格的参数要加引号。前端不支持路径内冒号及底层 bind 的 `!` 高级后缀。自定义 bind 在默认绑定之后生效，相同目标以后者优先。

挂载受宿主权限约束，guest 写入会修改原宿主文件，不能因此获得 Android 存储权限。临时调用选项不会自动保存。

默认身份为 root。明确用户名须存在于 guest 普通 `/etc/passwd`，该文件和 `etc` 目录不能是软链接。数字 UID 找不到账户时，HOME 为 `/`、SHELL 为 `/bin/sh`、USER/LOGNAME 为数字 ID，默认 GID 等于 UID。明确 GID 可覆盖它。不会创建账户或添加补充组；guest 的虚拟补充组与真实 Android 组分离，宿主访问权限不变。

环境值在 guest shell 启动后导出，不会重配置宿主 tracer；修改 SHELL 变量不会改变已经选定的账户登录 shell。工作目录在 bind 应用后于 guest 内解析，进入失败时不执行目标命令。

## 保存默认配置

```sh
pdn config ubuntu --bind /sdcard:/mnt/shared --work-dir /root --env LANG=C.UTF-8
pdn config ubuntu --show
pdn login ubuntu
pdn login ubuntu --no-config
pdn config ubuntu --clear
```

`config` 传入启动选项时替换整份配置，不是增量追加；没有选项或使用 `--show` 时打印 JSON，`--clear` 删除配置，也支持 `--rootfs PATH`。

配置以受限、不可执行的数据保存到 rootfs 的 `.pdn-config`，权限为 0600，并原子替换。写入或清除前退出相关会话。损坏配置会拒绝启动，可用 `--no-config` 进入恢复会话后重配。`--show` 会显示保存的环境值。

临时指定的用户、目录和环境键覆盖保存值，bind 则追加并按后者优先。保存的宿主 bind 来源不存在时会报错，不会自动忽略。guest 命令本身不能保存。

## 复制与重命名

```sh
pdn clone ai-python ai-python-test
pdn rename ai-python-test workspace-python
pdn login workspace-python
```

clone 复制为独立 rootfs，生成新 ID 和时间，标记 `source=clone`，保留已知发行版来源、版本及摘要；未知旧来源可为 null。采用备份的复制规则，需要暂存归档和完整目标 rootfs 的空间。自身宿主绝对软链接转换为 guest 路径，内部 `.l2s` backing 重定位到目标，外部 backing 拒绝复制。

rename 直接移动目录，保留 ID、时间和来源；旧 rootfs 可继续没有元数据。它迁移自身宿主绝对链接、`.l2s` backing 与保存的内部 bind，识别 Android `/data/user/0` 与 `/data/data` 等目录别名。外部项目 bind 保持共享，普通文件内容与环境字符串中的路径不自动改写。

目标冲突拒绝覆盖；完全相同的实际名称拒绝操作，允许只改变大小写的 rename。两种操作持有全局安装锁和来源排他锁，活动实例返回 `operation_busy`，先退出会话。

普通失败及 SIGINT/SIGTERM 在发布前回滚；rename 恢复链接和配置、元数据的原始字节与权限。回滚失败报告 `rollback_failed` 并保留恢复快照，按建议检查或恢复备份。SIGKILL、断电后可用 `pdn recovery` 清理 clone 暂存，rename 需人工检查。

## 备份与恢复

```sh
pdn backup ubuntu /sdcard/ubuntu.tar.gz
pdn restore ubuntu-copy /sdcard/ubuntu.tar.gz
pdn login ubuntu-copy
```

备份要求真实实例目录且没有活动会话，持有来源排他锁与安装锁。输出须为来源 rootfs 外的新文件名，不覆盖已有文件或软链接；先写私有临时归档，成功后发布。PDN 外的宿主修改不受这些建议锁约束，备份时保持来源静止。

保留普通文件、常规权限、修改时间与软链接，迁移内部 PRoot 硬链接模拟关系。原生硬链接复制为独立文件，不保留共享 inode；PRoot 模拟链接可保留共享数据关系。不会通过软链接或 bind 把外部文件复制进归档。

排除宿主相关 `.pdn-config*`、`.pdn-tmp`、`/dev`、`/proc`、`/sys` 的内容及 socket/FIFO/设备节点。恢复不启用归档里的宿主配置，应重新 `pdn config`。不恢复宿主所有权，去掉 setuid/setgid，确保目录所有者 rwx。

restore 接受 rootfs 直接位于顶层的普通或 gzip tar，离线执行，不运行安装脚本或核验内置目录摘要。只能发布到配置的 rootfs 父目录，并要求新名称。上限为 100 万条目、单个普通文件 8 GiB、声明文件总数据 64 GiB；备份同限，深度最多 256。

解压保护目录逃逸与通过软链接写入，归档硬链接转换为相对别名。普通失败及可处理取消清理部分输出；强制终止可能留下 `.pdn-backup-*`、`.pdn-install-*`。发布要求宿主支持不覆盖 rename，失败时不退回覆盖目标。

## 删除实例

```sh
pdn uninstall alpine
pdn remove ubuntu --yes
```

删除 rootfs 的所有软件和文件，没有撤销。交互提示显示实际目录，只有 `y` 或 `yes` 确认，其他输入或 EOF 取消；调用方已经决定删除时用 `--yes` / `-y` 跳过确认。成功退出 0，取消退出 1，参数、锁与文件操作失败退出 2。

只能删除父目录的直接真实子目录，不支持任意 `--rootfs` 删除。拒绝来源软链接、大小写歧义、非目录、路径逃逸和以 `/` 为父目录。内部软链接只删除链接，不跟随目标；拒绝跨文件系统遍历。权限错误或中断可能留下部分删除的目录，修正问题后再次删除。

已有会话不会被强制终止。旧 PDN、原始 `proot` 和无关宿主程序可能不参与锁，应先自行停止；锁不是防恶意宿主修改的隔离机制。

## 退出码与事件

管理错误通常退出 2；guest 命令使用实际进程状态，应同时检查启动错误与 guest 结果。原始 CLI 保留 stdout/stderr 文本；App 可通过 Java/Kotlin 的操作接口接收独立标准流、JSONL 事件、最终结果、分类和建议。

完整字段与结果定义见[事件接口](pdn-events.md)，异步任务与终端见[AAR API](pdn-aar-api.md)。不应从终端文本猜测结构化错误，也不应把 fake root 或代理环境继承视为 Android 提权。

## 底层引擎与兼容功能

```sh
pdn proot --help
unset PROOT_NO_SECCOMP
pdn login alpine
```

ARM64 上的 `pdn login`、`pdn exec` 和 AAR 默认使用 `PDN_ACCEL=auto`。没有继承过滤器时直接尝试安装。继承模式为 2 时，先在独立子进程安装过滤器，验证 openat、newfstatat 和 execve 的事件顺序与返回值。查询、探测或安装失败时保留完整跟踪。原始 PRoot 入口在继承过滤器时默认完整跟踪，可显式指定 auto。

设置 `PDN_ACCEL=off` 可关闭加速。任何已设置的 `PROOT_NO_SECCOMP`（包括 `0` 或空字符串）都优先关闭加速。版本里的 `seccomp_filter = yes` 表示编译支持。短命令可能受探测启动耗时影响。

```sh
PROOT_NO_SECCOMP=1 PDN_PROFILE=1 pdn exec alpine -- /bin/sh -c 'find /usr -type f | wc -l'
unset PROOT_NO_SECCOMP
PDN_ACCEL=auto PDN_PROFILE=1 pdn exec alpine -- /bin/sh -c 'find /usr -type f | wc -l'
```

- `PDN_ACCEL=experimental` 直接尝试叠加过滤器，跳过探测。继承的系统策略始终生效。
- 对照 openat 和 fstatat64 的 `enter`、`exit` 计数可查看省掉的退出跟踪。`stat_skip=1` 表示支持在入口返回缺失错误，仅对绝对路径、末级 lstat 返回 ENOENT 且翻译后路径保持一致等条件下的查询生效。成功查询仍保留属主和链接修正。
- 继承策略的 TRAP 可能抢先于 TRACE。ARM64 的 `set_robust_list` 和 `rseq` 若被 TRAP 拦截，沿用 `ENOSYS` 兼容结果并保持加速。其他漏掉入口翻译的调用退回完整跟踪，确认是 ARM64 的 `svc #0` 后再重试这次未执行的调用。无法确认时传递原信号。直接返回 errno 的策略可能没有跟踪事件，实验模式需要按设备验证。
- `PDN_PROFILE=1` 在正常跟踪结束后向 stderr 输出汇总。主循环停止次数为 `stops`，收到的过滤事件为 `seccomp_events`，系统过滤信号和回退次数为 `sigsys`、`fallbacks`。事件数大于零表示观察到了加速事件。每项 `enter` 只统计进入 PRoot 翻译的调用，直接放行的调用不计入。`trap` 按调用名统计进入 SIGSYS 兼容处理的次数，不包含已抑制的信号。
- `bindings` 和 `comparisons` 分别统计映射查询和链表比较次数。引擎用首字节索引排除不可能命中的客体绑定，仍逐次解析符号链接。诊断默认关闭，计时建议关闭统计并交替运行多次。

在 Android 宿主上用已有实例对比不同模式，可选传入支持诊断的上一版程序。脚本用 `--no-config` 跳过实例配置，先独立采集统计，再按打乱的顺序各运行 7 次，检查退出码和标准输出并给出中位耗时。若 `seccomp_events=0`，本次没有观察到选择性跟踪。结果只代表当前宿主和实例。

```sh
python3 scripts/bench-pdn-accel.py build/proot-distro-nolib/arm64/pdn "$PDN_ROOTFS_DIR/ubuntu"
```

底层引擎自己的临时目录顺序为非空 `PROOT_TMP_DIR`、非空 `TMPDIR`、`/tmp`；这个默认行为与前端 login 创建 `.pdn-tmp` 不同。底层路径也须已经存在且可写。

Android 继承过滤器阻断 `openat2`、`faccessat2` 或 `renameat2` 时返回 `ENOSYS`，让调用方选择自身回退，不丢弃结构参数、访问标志或 rename 约束。没有回退的软件会失败；未被过滤器阻断的调用保留原有路径。SIGSYS 诊断通过引擎 stderr 的 verbosity 1 及以上输出，例如 `-v 1` 或 `PROOT_VERBOSE=1`。

可选 guest `/dev/full` 兼容由宿主设置：

```sh
PROOT_EMULATE_DEV_FULL=1 pdn login alpine
PROOT_EMULATE_DEV_FULL=1 pdn exec alpine -- /bin/sh -c 'printf x > /dev/full'
```

默认关闭；AAR 可设置返回的 ProcessBuilder 环境。启用后提供读零、写入 ENOSPC 的 guest 兼容行为，不创建 Android 内核设备；显式 bind 的其他文件保持原行为。会增加读写 syscall 追踪开销，仅覆盖常用同步、原生 64 位 guest I/O；读取可能最多返回 64 KiB 的短读，不支持 mmap，`preadv2` / `pwritev2` 支持零标志，标志非零时返回 `EOPNOTSUPP`。

## 构建与产物

编译、发布文件和许可证说明见[从源码构建与发布文件](pdn-build-and-release.md)。App 打包步骤见[接入教程](android-embedding.md)。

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

## 可选程序启动限制

```sh
pdn exec ubuntu --exec-cwd /usr/sbin/sshd /workspace --work-dir /workspace -- /usr/sbin/sshd -D
pdn login ubuntu --deny-exec /usr/bin/example
```

`--deny-exec /PROGRAM` 禁止执行该程序；`--exec-cwd /PROGRAM /DIRECTORY` 只允许从指定 guest 目录启动，精确匹配，可重复设置多个允许目录。禁止优先。规则只适用于本次 login/exec 及被追踪的子进程，不保存到 config；默认未启用。路径使用符号链接及 bind 解析，别名共享规则；规范绝对路径最多 512 字节，最多 128 条规则。

拒绝返回 EACCES，并向 stderr 及 JSONL 报告 `policy_exec_denied`。完整语义、SDK 接口和适用边界见 [执行规则](pdn-aar-api.md#可选执行规则)。这是启动控制，不限制程序运行后的资源访问，也不能按命令名区分 shell 内建、解释器内部操作或 BusyBox applet。

### 按命令名限制

```sh
pdn login alpine --deny-command rm --deny-command curl
pdn exec alpine --command-cwd apk /workspace --work-dir /workspace -- /sbin/apk --version
```

`--deny-command NAME` 禁止该 Linux 命令，`--command-cwd NAME /DIRECTORY` 限制其启动目录。可重复配置，也可混用路径规则。名字精确匹配程序文件名及已识别的 BusyBox/toybox applet，不会因为禁止 rm 而禁止整个 BusyBox。命令名、事件字段和适用边界见 [按命令名限制](pdn-aar-api.md#按-linux-命令名限制)。
