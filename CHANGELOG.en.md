# proot-distro-nolib changelog

[简体中文](CHANGELOG.md) | English · [README](README.en.md)

## v1.3.0 — 2026-12-21

- Added the standalone Android SDK `android/chdn-engine` (`io.github.emerladd:chdn-engine`, package `id.or.oo.chdn.engine`). It requires neither PRoot nor talloc. Its `libchdnptyjni.so` coexists with PDN’s JNI library. `CHDN_EVENT_OWNER_UID` gives the app ownership of event files written by root.
- Migrate explicitly from PRoot to chroot with `chdn restore <name> <archive|-> --from-pdn`, `ChdnRuntime.migrateFromPdn*`, or `ChdnDocuments.migrateFromPdn`. Migration restores symlinks targeting `.l2s.*` and `.proot.l2s.*` as real hardlinks.
- `chdn` automatically elevates through `su`, preserving `CHDN_ROOTFS_DIR`, the TTY, and stdin pipes. A guard prevents recursion. Set `CHDN_NO_AUTO_SU=1` to disable elevation.
- By default, a minimal tmpfs at `/dev` hides `/dev/block`, `/sys` is read-only, and reduced capabilities block escapes through `chroot` or `mount`. Opt out with `--danger` or `ChdnConfiguration.withDanger(true)`.
- Updated CI and release packaging for `chdn-engine-1.3.0.aar` and refreshed the Chinese and English README and CHDN guides.

## v1.2.0 — 2026-12-21

**`chdn` (`chroot-distro-nolib`)** is a standalone Linux backend for root users with no PRoot or talloc dependency. Its default `CHDN_ROOTFS_DIR` is separate from PDN’s. Each session isolates mounts with `unshare(CLONE_NEWNS)` and `MS_REC | MS_PRIVATE`. Mounts disappear when the namespace is destroyed. The kernel enforces `--bind-ro`, and nonzero UIDs receive the Android networking groups `AID_INET` (3003) and `AID_NET_RAW` (3004). See the [English](CHDN.en.md) and [Chinese](CHDN.md) guides.

A statically linked, decompressor-only build of **`libzstd`** (zstd 1.5.7, BSD-3-Clause) adds `.tar.zst` support for custom rootfs imports, backup restores and OCI image layers.

Private OCI registries can issue Basic or Bearer challenges. Set `PDN_OCI_USERNAME` and `PDN_OCI_PASSWORD` or supply `PDN_OCI_TOKEN` directly. Credentials are never persisted or logged.

`--mirror auto` uses `curl_multi` to send concurrent HTTPS HEAD requests within a shared 2.5-second budget. It tries the first successful mirror and falls back automatically if probing or downloading fails.

## v1.1.0 — 2026-12-21

Pull OCI/Docker images from Registry v2 with `pdn install oci --as <name> --image <ref> [--mirror <host|url>]`. Import a `docker save` or OCI layout archive from a file or stdin with `pdn install oci --as <name> --archive <path|->`.

Registry pulls select `linux/arm64` from multi-architecture indexes, handle Bearer token authentication automatically and strip credentials on cross-origin redirects. PDN rejects OCI manifests that declare zstd layers up front and verifies each OCI layer’s SHA-256 digest. Two-pass extraction applies OCI whiteouts (`.wh.<name>` and `.wh..wh..opq`) before writing each layer’s files. Run `pdn recovery` to clean up temporary files after a crash.

The Android SDK adds `PdnRuntime.installOciImage`, `installOciArchive`, `installOciFromStdin` and `PdnDocuments.installOci` overloads. `PdnCatalog` supports `distro="oci"`.

## v1.0.1 — 2026-12-21

Import a custom rootfs from a file, stdin or a URL with `pdn install custom --as <name> (--archive <path|-> | --url <http(s)://...>) [--sha256 <hex>]`. Android adds `PdnRuntime.installCustom*` and `PdnDocuments.installCustom`. Statically linked `liblzma` (XZ Utils 5.8.5) adds `.tar.xz` support alongside `.tar` and `.tar.gz`.

Prefer the Conscrypt CA store on Android 14+. Close an execution policy bypass through nested BusyBox/toybox dispatch and check `.pdn-tmp` with `lstat`. Handle zero-flag `preadv2` and `pwritev2` calls and ARM64 tagged pointers for `/dev/full`. Recover staging directories after `restore` or `clone` crashes.

Prevent hangs when cancelling a queued `PdnTask`. Use a single monotonic deadline in `PdnTerminalSession.close()`. Isolate child file descriptors and signal state in `ptyjni` and send signals to the whole process group.

Include consumer R8 rules in the AAR, package the Release AAR in CI and exclude legacy `jniLibs` binaries from source archives.

## v1.0.0 — 2026-10-13

First stable release, combining rootless Linux distribution management, original ELF, AAR and direct `.so` integration with complete PTY sessions and Java/Kotlin APIs.

Add optional execution policies: refuse program paths or Linux command names, require exact startup directories, and cover traced descendants plus recognized BusyBox/toybox dispatch. Refusal events expose program, command, directory, reason and counts. Disabled by default; not a security sandbox for untrusted code.

Validated original Android shell, AAR and direct `.so` Debug / R8 Release integration, including real file preservation/removal controls, apk directory restrictions and terminal interaction.

## v0.6.18 — 2026-10-12

Add explicit ordinary task stdin through `startInteractive()`, UTF-8/binary `writeStdin()`, ordered EOF via `closeStdin()` and `isStdinOpen()`. Bounded background input reports rejection and pipe failures; exit, cancellation and timeout clean up the pipe. Default stdin closure and full PTY support are preserved.

## v0.6.17 — 2026-10-12

Add interrupted-install inspection and explicit cleanup with persistent UUID, PID, start ticks and boot ID plus installation/session locks. Preserve unknown entries, installed systems and download cache. Java/Kotlin queries and cleanup builders are available, with example App controls.

## v0.6.16 — 2026-10-11

Add AAR document URI, descriptor and stream import/export for installation, restore and backup. Shell install/restore accept stdin and backup supports binary stdout.

## v0.6.15 — 2026-10-11

Add download-cache listing and clearing with distribution filters and byte usage. Provide typed Java/Kotlin queries and clearing methods; cleanup respects installation locks and preserves installed systems.

## v0.6.14 — 2026-10-11

Resume interrupted online installations by repeating the install; cached archives still require full SHA256 verification. Fix HTTPS proxy resume and partial-download error handling.

## v0.6.13 — 2026-10-10

Add instance cloning and renaming with Java/Kotlin APIs, identity handling and migration of internal links and saved binds.

## v0.6.12 — 2026-10-10

Add installation aliases and instance metadata for multiple independent environments from one distribution.

## v0.6.11 — 2026-10-10

Add optional guest /dev/full compatibility.

## v0.6.10 — 2026-10-10

Fix compatibility for Android-blocked access checks and rename operations without discarding flags.

## v0.6.9 — 2026-10-10

Fix GNU tar extraction failures in ordinary Android Apps and provide independent test Apps for both integration paths.

## v0.6.6 — 2026-10-09

Limit AAR native contents to PDN, loader and PTY JNI while retaining all terminal functionality; lite is an identical alias. Synchronize version reporting.

## v0.6.5 — 2026-10-09

Add AAR configuration, asynchronous tasks, cancellation, timeouts, independent terminals and distribution/mirror queries.

## v0.6.4 — 2026-10-09

Classify PRoot, loader and guest-command startup failures with Java/Kotlin handling interfaces.

## v0.6.3 — 2026-10-08

Add directory, network, storage and archive error classifications with recovery suggestions.

## v0.6.2 — 2026-10-08

Add a separate JSONL event channel and Java event, progress and result APIs.

## v0.6.1 — 2026-10-08

Add Kotlin management/execution wrappers and graphical Alpine package management; keep one official Debian source.

## v0.6.0 — 2026-10-06

Add accounts, working-directory/environment settings, backup and restore.

## v0.5.0 — 2026-10-06

Add exec and repeatable bind mounts.

## v0.4.1 — 2026-10-06

Fix unknown group-name warnings caused by Android supplementary groups.

## v0.4.0 — 2026-10-06

Add Ubuntu, Debian and Arch Linux ARM installers and sources.

## v0.3.2 — 2026-10-06

Add distribution removal and confirmation.

## v0.3.1 — 2026-10-06

Add Alpine mirrors, source selection and failure fallback.

## v0.3.0 — 2026-10-06

Add Alpine ARM64 online/offline installation with size and SHA256 verification.
