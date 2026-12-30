# proot-distro-nolib engine

[简体中文](proot-distro-nolib.zh-CN.md) | English · [README](../README.en.md)

Native ARM64 Android ELF, based on **PRoot 5.4.0-pr**.

For Java/Kotlin operation events, see [the event API and AAR guide](pdn-events.en.md).
`--version`, `-V`, and `--about` display the slanted NoLib logo and the project
version on separate lines, followed by the base version and original copyright
and license information.

The engine includes a native distribution-management frontend.
The same executable is built as `pdn` and `proot-distro-nolib`; either supports
`install`, `mirrors`, `login`, `exec`, `config`, `backup`, `restore`, `clone`, `rename`, `list` (alias `ls`), `uninstall` (alias `remove`), `help`, and `version`. No host Python, Bash, BusyBox, or app
package name is required. Android system libc/libdl are still required.

## Installing a distribution

```sh
export PDN_ROOTFS_DIR=/your/private/linux
pdn list --available
pdn install alpine
pdn install ubuntu
pdn install debian
pdn install arch
pdn login ubuntu
```

The default directory remains `$HOME/.local/share/pdn/rootfs`. Commands and
names ignore ASCII case, including `pdn INSTALL UBUNTU`. Built-in downloads are
ARM64/AArch64 and have a fixed size and SHA256 compiled into the executable.

### Directory errors in Android shell

The current working directory does not select the rootfs location. When
`HOME=/`, the default location is under `/.local/share/pdn/rootfs`, which
may not be writable. Set `PDN_ROOTFS_DIR` to a location writable by the
current user. Installation creates this parent directory itself; do not
pre-create the distribution directory such as `linux/alpine`.

An explicitly supplied `PROOT_TMP_DIR` or `TMPDIR` must already exist and
be writable and searchable. Login does not create those explicit paths.
When neither variable is set, it creates `.pdn-tmp` inside the selected
rootfs. Directory failures report the selected path, source variable,
system error and errno; missing temporary directories include a `mkdir -p`
hint. Creating a rootfs directory does not create a separate temporary
directory.

For an Android shell that can write to `/data/local/tmp`, for example:

```sh
export PDN_ROOTFS_DIR=/data/local/tmp/pdn-test/linux
export PROOT_TMP_DIR=/data/local/tmp/pdn-test/tmp
mkdir -p "$PROOT_TMP_DIR"
pdn install alpine
pdn login alpine
```

| Name | Pinned base | Compressed size | Rootfs sources in fallback order |
| --- | --- | --- | --- |
| `alpine` | Alpine 3.24.2 | 3.8 MiB | tuna, ustc, nju, official, dotsrc |
| `ubuntu` | Ubuntu Base 24.04.5 LTS (noble) | 28.5 MiB | tuna, ustc, official |
| `debian` | Debian 13 trixie slim, debuerreotype 20261005 | 28.8 MiB | official |
| `arch` | Arch Linux ARM 2026.08 | 790.9 MiB | tuna, ustc, nju, official |

`arch` is Arch Linux ARM, not the x86-64 Arch Linux distribution. Its full
upstream filesystem is about 2 GiB unpacked and includes hardware-related
packages. Allow several GiB of free space for the archive, rootfs and updates.
Debian uses one official route to an immutable upstream GitHub artifact;
no independent domestic mirror is configured. Rootfs provenance and checksums
are recorded in [the source catalogue](pdn-rootfs-sources.md).

```sh
pdn mirrors
pdn mirrors ubuntu
pdn install ubuntu --mirror ustc
pdn install DEBIAN --mirror OFFICIAL
pdn install arch --archive /path/to/ArchLinuxARM-2026.08-aarch64-rootfs.tar.gz
```

Network, HTTP, size and SHA256 errors reject a download and try the next
source using its own cache. Manual `--mirror` selection tries only that source.
All sources for one distribution must supply identical pinned content.
Ctrl+C/SIGTERM stop the operation, without switching to another source.
This is fixed-order fallback, not automatic speed ranking.

After an online download is interrupted or cancelled with Ctrl+C / SIGTERM, repeat the same installation with the same rootfs management directory to automatically attempt resuming. The cache is stored in the selected `PDN_ROOTFS_DIR/.pdn-downloads`, keyed by the pinned SHA256 and a digest of the mirror URL. Only the exact same mirror URL reuses those bytes; switching sources never appends bytes from different mirrors. Transport errors and handled cancellation retain downloaded bytes, while ordinary extraction staging is still cleaned. Download progress includes cached bytes.

Resuming uses HTTP Range and validates the response range against the pinned total size before appending. If the server ignores Range, returns an invalid range or responds with HTTP 416, that source restarts from zero at most once. Every archive, including a full-size cache entry, must pass full-size and SHA256 verification before extraction. Corrupt cache entries are removed; a successful download cache is consumed after verification and copying into installation staging.

There is no automatic background retry or ETag / If-Range support. Use `pdn cache clear --yes` to reclaim download-cache space.

Connections time out after 8 seconds; a transfer below 1 KiB/s for 30 seconds
is stopped. Total transfer limits are 90 seconds for Alpine, 10 minutes for
Ubuntu/Debian and 30 minutes for Arch. If a dated archive is removed upstream,
update the catalogue; the installer will not silently accept a new checksum.

For built-in distributions, `--archive PATH` accepts only the pinned archive
and copies it into staging before verification. It cannot be combined with
`--mirror`. Local installation uses the first listed source's package settings.

Installation creates DNS configuration with 223.5.5.5 and 1.1.1.1. Alpine's apk
repositories and Ubuntu's apt repository follow the successful rootfs mirror.
Debian uses official Debian and Debian security repositories. Ubuntu/Debian
seed a CA bundle from Android's system certificates (or `PDN_CA_BUNDLE`) when
one is absent, and configure apt to use it explicitly with the root sandbox
user for PRoot compatibility. Debian's container-specific `docker-clean` apt
hooks are removed. Package signature verification stays enabled.

Arch writes a pacman mirror list with the selected mirror first and remaining
sources as fallback, keeps package signature verification, and disables the
pacman filesystem/syscall sandbox mechanisms unavailable inside PRoot. It runs
`pacman-key --init` and `pacman-key --populate archlinuxarm` inside the staged
rootfs before publishing the installation. No host Bash or GnuPG is required.
Without a supplied temporary directory, key initialization uses the rootfs
parent for shorter Unix socket paths. For unusually long host paths, set
`PROOT_TMP_DIR` to a short writable private directory. Upgrade Arch with
`pacman -Syu`; this installer supplies a pinned starting point for a rolling
release, not a permanently frozen package repository.

Existing entries, including files, symlinks and case variants, are never
deliberately replaced. An advisory lock excludes simultaneous installation
and uninstall operations. Extraction uses `.pdn-install-UUID` staging under
the rootfs parent; the final name appears only after configuration and any
key initialization succeed. Normal errors, Ctrl+C and SIGTERM clean staging.
SIGKILL or power loss can leave hidden staging directories; inspect them with
`pdn recovery list` and use explicit cleanup.

Extraction rejects absolute/traversing entry paths, writes through symlinks,
and device/FIFO entries. Hardlinks become relative symlink aliases because
Android app domains can prohibit native hardlink creation. Ordinary file
permissions and sticky bits are preserved; directories receive owner rwx
access for rootless operation, while setuid/setgid bits and host ownership are
not restored. A DNS symlink supplied by a built-in distribution is replaced without
following its target. Unpacked data is bounded at 512 MiB for Alpine, 1 GiB for
Ubuntu/Debian and 4 GiB for Arch; entries and individual file sizes are bounded.

HTTPS certificate and hostname verification remain enabled. Downloads use
Android's `/system/etc/security/cacerts`; `PDN_CA_BUNDLE` optionally supplies a
PEM trust file. Host proxy settings follow libcurl behavior. No Android package
name or service request is needed, and existing installed systems are unchanged.

### Importing a custom rootfs

```text
pdn install custom --as <name> --archive <path|-> [--sha256 <hex>]
pdn install custom --as <name> --url <http(s)://...> [--sha256 <hex>]
```

Import a `.tar`, `.tar.gz`, `.tar.xz` or `.tar.zst` archive from a local file, stdin
(`--archive -`) or an HTTP/HTTPS URL. Optionally pass `--sha256 <hex>` to
verify the archive against a 64-digit hexadecimal SHA256 before extraction.

PDN adds DNS configuration and a CA bundle only where missing. It preserves
existing configuration and package repositories.

### Importing an OCI/Docker image

```text
pdn install oci --as <name> --image <ref> [--mirror <host|url>]
pdn install oci --as <name> --archive <path|->
```

Use `--image` to pull from Registry v2 (for example, `alpine:3.21`). An optional
`--mirror` host or URL overrides the registry endpoint. PDN handles Bearer
token challenges and selects `linux/arm64` from multi-architecture indexes.
Use `--archive` to read a `docker save` or OCI layout tar from a file or stdin (`-`).

PDN applies layers from base to top. Supported layer formats are `.tar`,
`.tar.gz`, `.tar.xz` and `.tar.zst`. A whiteout `.wh.<name>` removes
the named entry from lower layers. An opaque marker `.wh..wh..opq` hides all
lower-layer entries in that directory. Both preserve entries in the current layer.

PDN fills in missing DNS configuration and CA bundles while preserving existing
files and package repositories.

## Named instances, clone and rename

```sh
pdn install alpine --name ai-python
pdn clone ai-python ai-python-test
pdn rename ai-python-test workspace-python
pdn list --json
```

New destination names allow up to 128 ASCII characters, starting with a letter,
digit or underscore and continuing with letters, digits, underscores, dots or
hyphens. Conflicts are case insensitive. Clone generates a new ID/time and
`source=clone`; rename preserves identity and provenance. Both migrate owned
links and saved internal binds, recognize directory aliases, retain external
binds, and refuse active sessions or existing destinations. Ordinary failures
and handled cancellation roll back before publication; after SIGKILL or power loss,
`pdn recovery` can clean clone staging. Rename rollback requires manual review. See [distribution management](pdn-distributions.en.md)
for copying limits and configuration behavior.

## Uninstalling a local rootfs

```sh
pdn uninstall alpine
pdn remove DEBIAN
pdn uninstall ubuntu --yes
```

Version 0.3.2 removes a named immediate child of `PDN_ROOTFS_DIR`, or the default
`$HOME/.local/share/pdn/rootfs`. This also supports manually extracted systems,
not just Alpine installed by pdn. The resolved path is displayed before removal.
Only `y` or `yes` (case-insensitive) confirms the prompt; other input or EOF
cancels with exit status 1. `--yes` / `-y` skips confirmation for callers that
already obtained the user's approval. Success returns 0; invalid input, locks
and removal errors return 2.

Removal deletes the whole rootfs, including software and user files. There is
no undo. Root symlinks, ambiguous case variants, non-directories, paths such as
`../debian`, and `/` as the rootfs parent are rejected. There is no arbitrary
`--rootfs` removal option. Symlinks inside the rootfs are unlinked without
traversing their targets. Other rootfs directories remain in place. Traversal
rejects directories on another filesystem and grants owner permissions to
readable directories when necessary; inaccessible directories can cause a
partial failure that is reported explicitly.

Install and uninstall share an exclusive advisory lock. New `pdn login`
sessions hold a shared root-directory lock, so uninstall refuses an active
session and new logins are blocked during confirmation/removal. Exit sessions
first; the command does not kill them. Older pdn binaries, the raw `proot`
entry point, and unrelated host programs do not participate in these locks:
stop them before uninstalling. This is not isolation against hostile host
renames or privileged bind mounts. Interruption or permission errors can leave
a partially deleted rootfs; correct the problem and repeat uninstall to finish.

## Local rootfs usage

For distributions outside the built-in catalogue, root filesystems
must already be extracted into app-accessible directories.
For example, with `/your/private/linux/Ubuntu/bin/sh` present:

```sh
export PDN_ROOTFS_DIR=/your/private/linux
pdn list
pdn login ubuntu
pdn LOGIN UBUNTU
pdn login --rootfs '/your/private/another rootfs'
pdn login ubuntu -- /usr/bin/id
pdn login ubuntu -- /bin/sh -c 'echo hello; uname -r'
pdn version
```

Without `PDN_ROOTFS_DIR`, named lookup uses `$HOME/.local/share/pdn/rootfs`.
There is no registration or copying step: each immediate child directory is
one rootfs; symlinks to existing rootfs directories are also accepted. Names
allow ASCII letters, digits, dots, underscores and hyphens, excluding leading
dots. ASCII command and name matching ignores case. Paths, environment variable
names and guest command arguments retain their exact spelling. If two entries
differ only in case, login reports ambiguity; use `--rootfs` to select one.
`list` lists local directories; it does not validate or download distributions.

Login enables the existing `--link2symlink` and `-L` compatibility options,
including support for apk temporary-file linking on Android. It starts as fake
root, binds `/dev`, `/proc`, `/sys`, and uses the existing
fake kernel release `6.17.0-pr`. It enters `/root` when available, otherwise `/`,
and selects guest `/bin/bash` if executable, falling back to `/bin/sh`.
Explicit commands start in `/` and preserve argument boundaries via guest
`/bin/sh` and `exec "$@"`. Shell expressions require explicit `/bin/sh -c` as
shown above. Standard input/output and the guest exit status are preserved.
Background guest processes are terminated when the primary command exits.

Since v0.5.0, `exec` runs an explicit command using the same environment and
session lock as `login`. It requires `-- COMMAND ARG...` and never falls back
to an interactive shell. Both commands accept repeatable `--bind` (`-b`)
options after the name or `--rootfs PATH`, before the command separator:

```sh
pdn login ubuntu --bind /sdcard:/mnt/shared
pdn exec ubuntu -- /usr/bin/id
pdn exec ubuntu -b '/sdcard/My Files:/mnt/shared' -- /bin/ls /mnt/shared
pdn exec --rootfs /your/private/linux/ubuntu -- /bin/sh -c 'echo hello; id'
```

Binding syntax is `HOST[:GUEST]`. The host must be an existing, app-accessible
regular file or directory. Relative host paths resolve from the caller's current
directory. The guest destination must be absolute; if omitted, it defaults to
the canonical host path. Quote paths containing spaces. Colons within paths
and PRoot's advanced `!` binding suffix are not supported by this frontend.
Explicit bindings follow the default `/dev`, `/proc`, `/sys` bindings.
Bindings are writable within the host app's permissions: guest writes affect
the original host files. They apply only to the current invocation and are
not saved for future sessions. This does not grant Android storage permission.

Since v0.4.1 fake-identity sessions start with an empty virtual supplementary
group list, so Android app groups are not exposed by `groups` or `id`. Guest
`setgroups` updates a private list, inherited across fork/exec, while the real
Android supplementary groups remain unchanged for host file/network access.
This applies to existing rootfs without rewriting `/etc/group`; replace the
binary and start a new login session. The native ARM64 path is regression-tested.

The frontend sets guest HOME/USER/LOGNAME/PATH/SHELL/TMPDIR and removes host
LD_PRELOAD, LD_LIBRARY_PATH, ENV and BASH_ENV. Other variables are inherited;
this is not an environment isolation or security boundary. The guest needs
its own `/bin/sh`, libraries and normal rootfs directories such as `/tmp`.
It does not overwrite DNS, account files or package-manager configuration.

For loader temporary files, login uses nonempty `PROOT_TMP_DIR`, then `TMPDIR`;
otherwise it creates `.pdn-tmp` within the selected rootfs with mode 0700.
Explicit temporary directories must already exist and be writable.
`PROOT_LOADER` remains available for hosts needing the external loader;
PDN login, exec and the AAR default to automatic seccomp selection. See the acceleration section.
Paths come from the caller or filesystem, never from a hardcoded app package.
An Android service integration would need the host app's actual interface;
a package name alone does not provide such an interface.

The legacy engine interface remains available as `pdn proot [options] [command]`
or `proot-distro-nolib [options] [command]`. Bare `pdn` and `pdn --help` show
manager help. `pdn proot --help` shows the engine's options.

Automatic mirror speed ranking and additional distro installers are deferred. This release targets ARM64 Android hosts that permit the
existing engine to run; it does not add other operating-system/CPU support.

## Saved startup settings and users

```sh
pdn config ubuntu --bind /sdcard:/mnt/shared --work-dir /root --env LANG=C.UTF-8
pdn config ubuntu --show
pdn login ubuntu
pdn exec ubuntu --work-dir /tmp --env EXAMPLE='two words' -- /usr/bin/env
pdn login ubuntu --user root
pdn login ubuntu --no-config
pdn config ubuntu --clear
```

`config NAME [options]` replaces the entire saved configuration. With no options
or `--show`, it prints JSON; `--clear` removes it. The same `--rootfs PATH`
selector as login is accepted. Configuration is stored as bounded, non-executable
data in the rootfs `.pdn-config`, with mode 0600 and atomic replacement. Exit all
sessions before writing or clearing settings. Invalid files fail closed; use
`--no-config` to start a recovery session. Saved settings are removed with the
rootfs on uninstall. Configuration can contain environment values; `--show`
prints those values as supplied.

Supported startup options for config, login and exec:

| Option | Behavior |
| --- | --- |
| `--bind`, `-b HOST[:GUEST]` | Repeatable; canonical host paths saved. Invocation binds follow defaults. |
| `--user`, `-u USER[:GID]` | Guest username or numeric UID, optionally with numeric GID. |
| `--work-dir`, `-w /PATH` | Absolute guest initial directory, for both interactive and explicit commands. |
| `--env`, `-e KEY=VALUE` | Repeatable; exact values, last assignment to each key wins. |
| `--no-config` | Login/exec only: ignore all saved settings for this invocation. |

Invocation user, working directory and environment values override the saved
values. Bindings are appended, with later destinations taking precedence. A
missing saved bind source is an error; bypass with `--no-config` or replace the
configuration. Commands and option names ignore ASCII case; user names, paths,
environment keys and values retain exact case. Guest commands cannot be saved.

The default identity remains root. An explicitly selected username must exist
in the guest's regular `/etc/passwd`; neither the file nor its `etc` directory
may be a symlink. Numeric UIDs use matching passwd metadata when available;
otherwise HOME is `/`, SHELL is `/bin/sh`, USER/LOGNAME are the numeric ID and
GID defaults to that UID. An explicit numeric GID overrides it. This does not
create accounts or add supplementary group memberships. Identity is emulated
by PRoot and does not grant host permissions. Switching back to root is needed
for package management inside the guest.

Guest environment values are exported after the guest shell starts; they do not
reconfigure the host tracer. They may override HOME, USER and SHELL variables.
The chosen account's login shell still determines the executable shell.
An explicit work directory is resolved inside the guest after bindings are
applied; failure to enter it returns an error, without running the requested
command. Without an explicit directory, interactive login uses HOME (then `/`
as a fallback), while exec retains its existing `/` starting directory.

## Backing up and restoring

```sh
pdn backup ubuntu /sdcard/ubuntu.tar.gz
pdn restore ubuntu-copy /sdcard/ubuntu.tar.gz
pdn login ubuntu-copy
```

Backup requires a named real rootfs directory with no active pdn sessions.
It holds an exclusive root lock and the install/uninstall lock. Choose a new
output filename outside the source rootfs; existing files, symlinks and archive
names are never replaced. Gzip-compressed tar output is first written to a
private temporary file and published only on success. Host-side changes made
outside pdn are not covered by its advisory locks: keep the source quiescent.

Backups preserve regular file contents, ordinary file permissions, modification
times and symlinks. Internal PRoot hardlink-emulation links are made portable
and relocated on restore. Known hardlink backing paths outside the rootfs are
rejected instead of silently producing an incomplete portable backup. Raw
native hardlinks are copied as separate files; normal PRoot hardlink-emulation
links retain their shared data behavior. Files reached through symlinks and
host bind mounts are not copied into the archive.

Host-specific `.pdn-config*`, loader scratch `.pdn-tmp`, contents of `/dev`,
`/proc`, `/sys`, and sockets/FIFOs/device nodes are excluded. Restore does not
activate saved host settings from an input archive; configure new host paths
with `pdn config` after migration. Host ownership is not restored, setuid/setgid
bits are stripped, and directory owner rwx permission is ensured for rootless
operation and cleanup. This is a portable application rootfs backup, not a
privileged filesystem image.

Restore accepts uncompressed or gzip tar with the Linux rootfs directly at the
archive's top level. It works offline and performs no installation scripts,
package reconfiguration or catalogue checksum validation. Use archives you
intend to run as guest Linux. Destination names are checked case-insensitively;
a new name is required, so a failed restore cannot replace an existing system.
Only the configured rootfs parent is supported, not arbitrary destination paths.

Extraction occurs in a private staging directory, with traversal and symlink-write
protection. Archive hardlinks become relative aliases as in the installer.
Limits are 1,000,000 entries, 8 GiB per regular file and 64 GiB total declared
file data. Backup imposes the same limits and a maximum directory depth of 256.
Errors and handled SIGINT/SIGTERM remove partial output/staging; SIGKILL or power
loss can leave `.pdn-backup-*` or `.pdn-install-*` scratch entries. Successful
publication requires the host's no-replace rename support; it fails instead of
falling back to overwriting a destination.

## Building and release files

See [building and release files](pdn-build-and-release.en.md) for compilation, artifacts and license materials.

## Runtime behavior

For direct legacy engine calls, temporary directory selection is:

1. A nonempty `PROOT_TMP_DIR`.
2. A nonempty `TMPDIR`.
3. `/tmp`.

The selected directory must already exist and be writable by the host App.
Many Android hosts do not provide `/tmp`; set one of the environment variables
to a private directory in that host. An invalid explicitly selected directory
is reported rather than silently replaced.

SIGSYS diagnostics use PRoot's existing stderr logging at verbosity 1 or higher
(`-v 1` or `PROOT_VERBOSE=1`). They no longer write to a fixed App's cache.
The SIGSYS emulation handlers remain intact. Port-remapping messages refer to
PRoot rather than a particular host App. Upstream attribution and license
references remain in the source.

## Seccomp acceleration

The tracer checks `PR_GET_SECCOMP` before starting the guest. With no inherited
filter it tries to install its own filter. In mode 2, ARM64 `pdn login`,
`pdn exec` and the AAR default to `PDN_ACCEL=auto`. A disposable child installs
the filter and tests openat, newfstatat and execve events and results.
Query, probe or installation failure keeps full tracing. The raw PRoot CLI
keeps full tracing with inherited filters unless explicitly opted in.

To allow automatic selection, run `unset PROOT_NO_SECCOMP` before `pdn login`
or `pdn exec`. To disable acceleration, use `export PROOT_NO_SECCOMP=1`.
Any existing value, including `0` or an empty string, disables acceleration.
Engine verbose output contains `ptrace acceleration ... enabled` when the
filter is active; `built-in accelerators: ... seccomp_filter = yes` in version
output only confirms compile-time support.

### ARM64 acceleration diagnostics

Compare output and exit status on each target device before timing the workload.

```sh
PROOT_NO_SECCOMP=1 PDN_PROFILE=1 pdn exec alpine -- /bin/sh -c 'find /usr -type f | wc -l'
unset PROOT_NO_SECCOMP
PDN_ACCEL=auto PDN_PROFILE=1 pdn exec alpine -- /bin/sh -c 'find /usr -type f | wc -l'
```

The inherited policy remains in force. `PDN_ACCEL=off` forces full tracing.
`PDN_ACCEL=experimental` attempts stacking without the probe.
`PROOT_NO_SECCOMP` takes precedence over both. Compare `enter` and `exit`
counts for openat and fstatat64. With `stat_skip=1`, an absolute path
that failed the final lstat with ENOENT can return that error at entry
if translation preserves the path. Successful stats still get ownership
and link fixups. The probe adds startup time to short commands.

An inherited TRAP can take precedence over TRACE. On ARM64, trapped
`set_robust_list` and `rseq` calls retain the existing `ENOSYS` result while
selective tracing continues. For other missed entries the
accelerated thread returns to full tracing and retries the unexecuted call
once after verifying an ARM64 `svc #0`. Otherwise the signal is delivered.
Policies returning errno directly may generate no trace event.

`PDN_PROFILE=1` prints aggregate counts on stderr at normal tracer shutdown.
`stops` counts main loop stops, `seccomp_events` counts observed acceleration
events, and `sigsys` and `fallbacks` count seccomp signals and transitions back
to full tracing. The per-call `enter` counts cover translated entries only.
`bindings` counts lookups and `comparisons` counts list comparisons. A first-byte
index skips irrelevant guest bindings while symlinks are resolved afresh.
The `trap` lines count calls reaching SIGSYS compatibility handling by name,
excluding suppressed signals. Leave profiling off for timing.

On the Android host, benchmark an installed rootfs with the following command.
The script skips instance configuration, collects profiles separately, then
shuffles mode order for seven runs, comparing stdout and checking exit codes.
Use `--previous PATH` to add an older binary supporting `PDN_PROFILE`.
Check that the experimental profile actually reports acceleration events.

```sh
python3 scripts/bench-pdn-accel.py build/proot-distro-nolib/arm64/pdn "$PDN_ROOTFS_DIR/ubuntu"
```

### Blocked openat2 in Android App environments

When an inherited Android seccomp filter traps `openat2`, PDN returns `ENOSYS` instead of rewriting its structure-pointer arguments as `openat` flags. Programs such as GNU tar can then select their own `openat` fallback. PDN does not silently discard `openat2` resolution constraints. Programs requiring `openat2` without a fallback receive an unsupported-syscall error. Calls not trapped by seccomp retain their existing behavior.

### Blocked access and rename calls

Blocked `faccessat2` and `renameat2` also return `ENOSYS`. PDN does not drop access-check flags or turn `RENAME_NOREPLACE`, `RENAME_EXCHANGE` or `RENAME_WHITEOUT` into an ordinary rename. The caller must choose an appropriate fallback; software requiring these operations without a fallback receives an unsupported-syscall error. This policy applies to blocked calls, including zero flags, and leaves the existing unblocked syscall path unchanged.


### Optional guest /dev/full

On ARM64, set `PROOT_EMULATE_DEV_FULL=1` in the Android host environment before launching a guest:

```sh
PROOT_EMULATE_DEV_FULL=1 pdn login alpine
PROOT_EMULATE_DEV_FULL=1 pdn exec alpine -- /bin/sh -c 'printf x > /dev/full'
```

For AAR hosts, set the variable on the returned `ProcessBuilder` environment before starting the process. A value of `0`, another value, or an unset variable leaves the feature disabled.

When the native host `/dev/full` is absent or inaccessible, this supplies a guest compatibility device. It does not create an Android kernel device. Reads return zeros and writable writes fail with `ENOSPC`; descriptors retain identity across duplication and process inheritance. An explicit bind of another file over `/dev/full` retains its behavior. Ordinary files and `/dev/zero` are unaffected.

Enabling compatibility adds read/write syscall tracing and has overhead. Default sessions retain their existing acceleration policy. This implements common synchronous device operations, not a complete virtual kernel; advanced asynchronous I/O interfaces are outside its supported scope. Emulated reads may return a short result of at most 64 KiB; callers must handle short reads normally. The emulation supports native 64-bit guest calls; `preadv2` and `pwritev2` support zero flags and return `EOPNOTSUPP` for nonzero flags. The device cannot be memory-mapped. Host-side manager operations still need a real host `/dev/full` for that test.

## Download cache management

Interrupted downloads are stored in `.pdn-downloads` under the selected rootfs management directory, separately from installed systems. Inspect all cached downloads or one distribution:

```sh
pdn cache list
pdn cache list alpine
pdn cache list --json
```

The listing provides cached bytes, distribution and mirror, expected archive size and update time. Unrecognized old sources have null metadata. Cached byte counts do not mean the content has passed verification. A distribution filter includes only entries identified as belonging to that distribution.

```sh
pdn cache clear alpine --yes
pdn cache clear --yes
```

Clearing requires explicit confirmation and removes only ordinary PDN download-cache files. It does not remove installed rootfs, project files or other cache directories. The next installation downloads cleared data again. An active installation or conflicting lock returns `operation_busy`; wait and retry. Suspicious symlinks, nonregular files and multiply linked cache files are rejected; unknown content is never removed recursively.


## Archive input/output streams

Use `-` as the archive path: install/restore read stdin; backup writes binary gzip to stdout without status text.

```sh
pdn install alpine --name workspace --archive - < alpine-rootfs.tar.gz
pdn restore workspace-copy - < backup.tar.gz
pdn backup workspace - > backup.tar.gz.part && mv backup.tar.gz.part backup.tar.gz
```

Archives can also pass through pipes. For a custom rootfs, use `pdn install custom --as work --archive -`. Stream output cannot be rolled back: remove incomplete output after failure and check each process exit status in pipelines. Path-based backup still refuses overwriting existing files, while Shell redirection itself creates/truncates the destination. Redirect backup stdout away from an interactive terminal. See the [AAR API](pdn-aar-api.en.md) for Android document access.


## Interrupted installation checks and cleanup

```sh
pdn recovery list
pdn recovery list --json
pdn recovery clear 0123456789abcdef0123456789abcdef --yes
pdn recovery clear --yes
```

Inspect first and use an ID from the list to clean one entry. Without an ID, only provably interrupted install, restore or clone staging is removed. Cleanup does not resume extraction or repair Linux. Published rootfs, project directories and `.pdn-downloads` resume cache are preserved; retrying install may still reuse download cache.

Install, restore and clone persist a random 128-bit UUID (32 lowercase hexadecimal characters), PID, process start ticks, available boot ID, target and phase. Entries have interrupted, active or unknown status and a reason. A matching PID with different start ticks indicates PID reuse; a different boot ID indicates a previous system boot. A missing original process also proves interruption. A missing /proc entry alone is insufficient: a signal-free `kill(pid, 0)` probe checks existence; live or permission-denied owners are retained. Insufficient identity or /proc access, legacy records, damaged metadata and unproven ownership remain unknown and are retained.

Queries and cleanup hold the installation lock. Installation, backup, clone/rename or another cleanup can return operation_busy. A staging rootfs session lock also prevents deletion while in use. Cleanup does not follow symlinks or cross mounts, and checks all selected trees before deletion. Storage failure or cancellation may leave partial staging; inspect again following the error advice. Host permissions still apply; deletion is refused when mount identity cannot be verified.

Legacy installation directories are listed for manual review. Older `.pdn-restore-*` and `.pdn-clone-*` directories lack recovery records and remain outside the list. Rename transactions and AAR document staging remain unsupported. Published-system damage after power loss is outside this repair scope. With an unavailable boot ID, cleanup requires other evidence proving that the original process is absent or has a different identity; unprovable state is retained.

## Optional program startup restrictions

```sh
pdn exec ubuntu --exec-cwd /usr/sbin/sshd /workspace --work-dir /workspace -- /usr/sbin/sshd -D
pdn login ubuntu --deny-exec /usr/bin/example
```

`--deny-exec /PROGRAM` refuses that program. `--exec-cwd /PROGRAM /DIRECTORY` permits startup only from the exact guest directory; repeat it to allow several directories. Deny takes precedence. Rules apply only to the current login/exec and traced descendants, are not saved in config, and are disabled by default. Symlink and bind resolution makes aliases share rules. Use normalized absolute paths, at most 512 bytes, and at most 128 rules.

Refusal returns EACCES and reports `policy_exec_denied` through stderr and JSONL. See [execution policy](pdn-aar-api.en.md#optional-execution-policy) for full semantics and SDK integration. Startup rules do not restrict later resource access or distinguish shell builtins, interpreter operations or BusyBox applets by command name.

### Restrict command names

```sh
pdn login alpine --deny-command rm --deny-command curl
pdn exec alpine --command-cwd apk /workspace --work-dir /workspace -- /sbin/apk --version
```

`--deny-command NAME` refuses that Linux command; `--command-cwd NAME /DIRECTORY` limits its startup directory. Repeat rules and combine them with path rules. Names match program filenames and recognized BusyBox/toybox applet dispatch; refusing rm does not disable the entire BusyBox. See [command-name rules](pdn-aar-api.en.md#restrict-linux-command-names) for names, event fields and scope.
