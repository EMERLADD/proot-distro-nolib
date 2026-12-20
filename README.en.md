# proot-distro-nolib

[简体中文](README.md) | English

**[Rooted device? Run Linux with chdn and kernel chroot →](CHDN.en.md)**

**ARM64 Android**. Find the current version on [GitHub Releases](https://github.com/EMERLADD/proot-distro-nolib/releases) and changes in [CHANGELOG](CHANGELOG.en.md).

Rootless Linux distribution manager and embeddable SDK for ARM64 Android. Run Debian, Ubuntu, Alpine and Arch without Termux.

[![Maven Central](https://img.shields.io/badge/Maven_Central-1.2.0-0969da)](https://central.sonatype.com/artifact/io.github.emerladd/pdn-engine/1.2.0)

## Quick start

[![Debug Android](https://img.shields.io/badge/Debug%20Android-6f42c1?style=for-the-badge)](docs/pdn-shizuku-android-shell.en.md)
[![Embed in my App](https://img.shields.io/badge/Embed%20in%20my%20App-0969da?style=for-the-badge)](docs/android-embedding.en.md)
[![Use in a Shell](https://img.shields.io/badge/Use%20in%20a%20Shell-238636?style=for-the-badge)](docs/pdn-shell.en.md)

## Contents

In-page navigation may not work in GitHub for Android. Open a standalone guide using the buttons above, or view this page in a browser.

- [0. What is this?](#0-what-is-this)
- [1. Requirements and permissions](#1-requirements-and-permissions)
- [2. Downloads and updates](#2-downloads-and-updates)
- [3. Quick start](#3-quick-start)
- [4. Verified use cases](#4-verified-use-cases)
- [5. Documentation](#5-documentation)
- [6. Building and contributing](#6-building-and-contributing)
- [7. Origins and licenses](#7-origins-and-licenses)
- [8. Frequently asked questions](#8-frequently-asked-questions)
- [9. Current limitations](#9-current-limitations)

## 0. What is this?

**PDN is a rootless Linux distribution manager and embeddable SDK for ARM64 Android, based on [pr](https://github.com/oonid/pr).** It combines the PRoot engine, downloads, verification, extraction and distribution management in one ARM64 Android program. It lets Android devices run Linux environments without installing Termux or requiring the host to provide Bash, Python, curl or tar.

<p align="center">
  <img src="docs/images/mt-ubuntu-highlighted.png" alt="Ubuntu running through PDN in MT Manager’s built-in terminal, with the MT private directory highlighted" width="420">
</p>

**Device demonstration: from MT Manager into Ubuntu.** MT Manager’s built-in terminal emulator runs an Android shell with ordinary App privileges. The yellow outline marks MT’s private directory, `/data/user/0/bin.mt.plus/files/term/home`. Running `pdn login Ubuntu` enters Ubuntu 24.04 LTS (ARM64). Linux `root` is simulated by PRoot and does not grant Android root privileges; this path requires neither Termux nor Shizuku. The screenshot retains its original version number; see the [unannotated original](docs/images/mt-ubuntu-original.jpg).

- **Manage Linux directly**: install, log in, execute commands, bind project directories, save configuration, back up, restore and remove distributions.
- **Callable from other APKs**: two integration options, AAR and directly packaged `.so` files, for workspaces, AI frontends and other Apps needing Linux execution.
- **GUI and terminal support**: Java/Kotlin APIs provide structured events, error suggestions, asynchronous tasks and independent PTY terminal sessions. The host draws the interface.
- **Host-controlled paths**: executable, data, cache and project directories come from arguments or the host, without binding to MT Manager, Termux or a fixed App package name.
- **Android debugging when permissions allow**: starting PDN from Shizuku/rish or ADB shell lets Linux call Android debugging commands such as `cmd`, `settings` and `getprop` with inherited privileges.

The main paths above have been verified with **MT Manager, an independent APK built with the AAR, and an independent APK directly packaging `.so` files**. See [verified use cases](#4-verified-use-cases) for results. The Android debugging path verifies system commands with ADB shell-level privileges, not actual Android root or the full functionality of a standalone adb client inside Linux.

| Integration method | Best suited for |
| --- | --- |
| Original ELF (`pdn`) | Terminal tools, shell environments and MT Manager |
| AAR | Kotlin / Java Android Apps that want packaged APIs |
| Direct `.so` packaging | Android Apps that manage processes, events and PTY themselves |

`nolib` means no dependency on Termux dynamic libraries. PDN still uses Android's `libc.so` and `libdl.so`; download, TLS and extraction components are statically linked. AAR integration also needs the Kotlin standard library: Maven brings it transitively, while local AAR imports require it explicitly.

## 1. Requirements and permissions

- **Architecture and version**: ARM64 / AArch64 is currently provided. The standalone ELF targets Android API 24; AAR/JNI integration requires API 28 or later.
- **Execution and tracing**: the host must permit executable launch, PRoot process tracing and related system calls. Ordinary Apps can deploy the programs to `nativeLibraryDir` as described in the integration guide.
- **Linux storage**: an accessible directory supporting Unix permissions and symbolic links, such as App-private storage or Android shell's `/data/local/tmp`. `/sdcard` is suitable for downloads, backups and shared files, not rootfs extraction.
- **Networking and shared files**: online installation needs network permission; shared storage requires the corresponding access permissions.

PRoot's root identity is simulated; the host's actual UID and SELinux restrictions still apply. Shizuku is an optional privilege entry point, not a requirement for installing or running Linux. See [shell deployment](docs/pdn-shell.en.md) and [App integration](docs/android-embedding.en.md).

## 2. Downloads and updates

Get matching files from [Releases](https://github.com/EMERLADD/proot-distro-nolib/releases) and verify `SHA256SUMS`:

| Use case | Files |
| --- | --- |
| Android shell / MT terminal | `pdn`, with matching `proot-loader` when an external loader is needed |
| Java/Kotlin App integration | `pdn-engine-VERSION.aar` |
| App-managed process launch | `libpdn.so`, `libproot-loader.so` |
| Source and license materials | `proot-distro-nolib-vVERSION-android-arm64.tar.gz` |
| Independent App integration tests | `pdn-aar-probe-VERSION-*-test.apk`, `pdn-so-probe-VERSION-*-test.apk` |

Both test Apps offer Debug and R8 Release builds demonstrating AAR / direct `.so` integration. All use test signing keys and are not production Apps.

The AAR contains Java/Kotlin APIs and three native files: PDN, its loader and PTY JNI. All terminal session APIs are retained; the host App provides the terminal interface. The standard and lite files have identical contents, so import either one. PDN and its loader use `.so` filenames for APK packaging but are invoked through processes; `libptyjni.so` is called through JNI.

Exit old Linux sessions before updating, replace the program and restore its executable permissions. Existing rootfs installations do not need reinstalling. Keep ELF, `.so`, AAR and loader versions aligned; both `pdn version` and `pdn --version` should report the current PDN version. Retain corresponding source and licenses when redistributing binaries.

See [building and release files](docs/pdn-build-and-release.en.md) for file structure and update precautions.

## 3. Quick start

### 3.1 Deploy the ELF in a terminal

Start with the [MT Manager terminal deployment guide](docs/pdn-shell.en.md): download the ELF, copy it into App-private storage, configure fixed storage paths and register the `pdn` short command. Running Linux from MT's ordinary terminal requires neither Shizuku nor Termux; other permitted Android shells can use their own directories.

### 3.2 Install and manage distributions

After deployment, install distributions, log in and run Linux commands. See [distribution management](docs/pdn-distributions.en.md) for sources, resume, instances, binds, backups and removal, or the [CLI manual](docs/proot-distro-nolib.md) for all commands.

### 3.3 Call Android debugging commands from Linux

For Android shell privileges, start through Shizuku/rish or ADB shell, then configure Android system mounts and a command entry inside Linux. See [debug Android](docs/pdn-shizuku-android-shell.en.md) for the complete flow and foreground connection requirements.

### 3.4 Integrate an App with the AAR

1. Enable `mavenCentral()` in the dependency repositories in `settings.gradle.kts`, then add the dependency below. The Kotlin standard library is transitive. Alternatively, import a local AAR and provide the standard library manually.
2. Configure network permission and native library extraction; provide executable, data, cache and project directories from the host.
3. Prepare operations with `PdnRuntime`, then start tasks and receive events and results through `PdnOperations`.
4. For interactive terminals, use `PdnTerminal`; the App renders the interface and handles the lifecycle.

```kotlin
dependencies {
    implementation("io.github.emerladd:pdn-engine:1.2.0")
}
```

For ordinary task input, use `startInteractive()`, `task.writeStdin()` and `task.closeStdin()`; see the [stdin API](docs/pdn-aar-api.en.md#ordinary-task-input-stdin). Default tasks still close input.

```java
PdnRuntime pdn = new PdnRuntime(host);
PdnOperations operations = new PdnOperations(pdn);
PdnTask task = operations.start(pdn.install("alpine"), listener);
```

`host` implements `ProotHost`; `listener` implements `PdnListener`. `install()` itself returns an unstarted `ProcessBuilder`. See [App integration](docs/android-embedding.en.md) for packaging, the [AAR API](docs/pdn-aar-api.en.md) for tasks, queries, configuration and terminals, and the [AAR example](examples/aar-probe/README.en.md) for a runnable project.

### 3.5 Integrate an App by directly packaging `.so` files

1. Place matching `libpdn.so` and `libproot-loader.so` under `app/src/main/jniLibs/arm64-v8a/`.
2. Enable native library extraction and locate the executables through `context.applicationInfo.nativeLibraryDir`.
3. Set rootfs, cache and bind directories through process arguments, then launch with `ProcessBuilder` or your own PTY layer.
4. Read structured results from the separate event channel; preserve stdout/stderr for Linux command output.

These ELFs are not invoked with `System.loadLibrary("pdn")`. Directory layout, environment and event details are in [App integration](docs/android-embedding.en.md) and the [event protocol](docs/pdn-events.en.md). See the [.so example](examples/so-probe/README.en.md) for a complete project.

## 4. Verified use cases

| Use case | Result |
| --- | --- |
| Maven Central integration | Java/Kotlin dependency resolution works; Debug and R8 Release Apps passed installation, command, event, stdin and PTY checks |
| MT Manager / Android shell | Install and start Linux; call Android debugging commands from Ubuntu with inherited shell privileges |
| Independent AAR APK | Debug and R8 Release passed initialization, installation, commands, events, workspace, asynchronous tasks and interactive terminal checks |
| Independent direct `.so` APK | Debug and R8 Release passed independent process, event and PTY integration checks |
| Install Linux software through a GUI | Installing nano and curl in Alpine, and HTTPS access passed |

Both APK paths run under ordinary Android App identities; simulated Linux root does not change host permissions.

## 5. Documentation

| Goal | Documentation |
| --- | --- |
| Call Android system debugging commands from Linux | [Debug Android](docs/pdn-shizuku-android-shell.en.md) |
| Install, log in, bind, configure, back up or remove Linux | [Distribution management](docs/pdn-distributions.en.md) |
| Embed PDN in another APK | [App integration](docs/android-embedding.en.md) |
| Deploy the original ELF in MT or another terminal | [Shell deployment](docs/pdn-shell.en.md) |
| Look up Java/Kotlin configuration, tasks, queries and terminals | [AAR API](docs/pdn-aar-api.en.md) |
| Handle events or investigate classified errors | [Event protocol](docs/pdn-events.en.md), [Error reference](docs/pdn-errors.en.md) |
| Check upstream archives and SHA256 | [Rootfs sources](docs/pdn-rootfs-sources.md) |
| Build from source and redistribute | [Building and releasing](docs/pdn-build-and-release.en.md) |
| Diagnose directory, version, permission or terminal issues | [Frequently asked questions](docs/pdn-faq.en.md) |
| Find complete CLI details | [Native CLI manual](docs/proot-distro-nolib.md) |

## 6. Building and contributing

Standalone PDN does not need Java, Gradle or Rust to build; the AAR needs the Android/Gradle toolchain. See [building and releasing](docs/pdn-build-and-release.en.md) for dependencies, NDK configuration, native and AAR artifacts and license delivery.

[Issues](https://github.com/EMERLADD/proot-distro-nolib/issues) are welcome for bugs, ideas and documentation improvements. Include the host App, Android version, `pdn version`, reproduction commands and error output. Do not include passwords, tokens, device serials or other private information. See [CHANGELOG](CHANGELOG.en.md) for changes.

## 7. Origins and licenses

The project is based on [oonid/pr](https://github.com/oonid/pr), retaining its Android PRoot adaptations and original author information. The engine comes from [PRoot](https://github.com/proot-me/proot) / [Termux PRoot](https://github.com/termux/proot); usage draws on [proot-distro](https://github.com/termux/proot-distro).

Build components include [talloc / Samba](https://www.samba.org/), [curl](https://curl.se/), [Mbed TLS](https://github.com/Mbed-TLS/mbedtls), [libarchive](https://www.libarchive.org/), [zlib](https://zlib.net/) and [XZ Utils](https://tukaani.org/xz/) (`liblzma`, 0BSD). The engine retains GPL-2.0-or-later, and talloc uses LGPL-3.0-or-later. See [LICENSE](LICENSE) and bundled license materials for each component's scope; the project cannot be uniformly declared MIT.

Retain corresponding source, third-party licenses and build information when redistributing binaries. See [release materials](docs/pdn-build-and-release.en.md).

## 8. Frequently asked questions

| Problem | Quick check |
| --- | --- |
| Rootfs or temporary directory is inaccessible | Check actual identity, explicit path variables, directory existence and permissions. |
| Updated version still reports an old release | Run with a full path; check PATH, copied files and embedded APK copies. |
| Rish is missing inside Ubuntu or the prompt stays at `>` | Define the Bash function first; cancel unfinished input with Ctrl+C and copy the complete code block. |
| Shizuku/rish disconnects | Keep the host foregrounded, check authorization and service status, and reconnect after a restart. |
| App cannot execute `.so` files | Check `nativeLibraryDir`, extraction and matching loader. |
| Command fails without a Java exception | Check `PdnResult.isSuccess()`, error code, reason and suggestion. |

See [frequently asked questions](docs/pdn-faq.en.md) for commands and troubleshooting paths.

## 9. Current limitations

- **Instance migration**: clone follows backup copying rules. Rename migrates rootfs-owned host-absolute links and saved binds; arbitrary file contents and environment strings are not rewritten. Handled SIGINT/SIGTERM can roll back; SIGKILL/power-loss recovery is not implemented.

- **Platform**: ARM64 Android is currently provided. There is no cross-architecture emulation or guarantee of compatibility with every ROM, App or permission environment.
- **Permissions and isolation**: PRoot provides neither actual root nor a security isolation boundary. Shizuku/shell privileges remain restricted by Android; a standalone adb client inside Linux is outside the debugging flow described here.
- **System call compatibility**: The native ELF selects its tracing path based on inherited seccomp filters and inspection results. Existing filters, inspection failures and explicit disabling use full tracing. Ordinary Apps and the AAR use the compatibility policy.
- **Distribution sources**: PDN supports pinned built-in archives, custom rootfs archives (`.tar`, `.tar.gz`, `.tar.xz`, `.tar.zst`) from local files, stdin or HTTP/HTTPS URLs, and OCI/Docker images. Pull from Registry v2 with `--image` and an optional `--mirror`, or import a local `docker save` or OCI layout tar with `--archive`. PDN supports zstd-compressed OCI layers. PDN does not yet support automatic mirror speed tests.
- **UI and background execution**: the AAR provides terminal sessions, without a terminal rendering widget or full desktop. There is no automatic background session service. The tested Shizuku flow requires the host to stay foregrounded.
- **Releases and updates**: The advanced feature for automatically fetching source, patching and updating PRoot on the device is not implemented.
- **Legacy pr interfaces**: the AAR excludes legacy pr native components. Retained compatibility classes with methods requiring old pr-cli cannot run those methods using only the PDN AAR.
