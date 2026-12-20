# PDN AAR API

[简体中文](pdn-aar-api.md) | English · [Back to README](../README.en.md)

The AAR packages PDN's native components and provides configuration objects, asynchronous tasks, independent terminals, and structured distribution queries. It requires Android 9 (API 28) or later and currently supports ARM64. Maven integration brings the Kotlin standard library transitively; local AAR imports require the host to supply it. Compose, coroutines, and Termux are not required.

## Artifacts and layout

Use `implementation("io.github.emerladd:pdn-engine:1.1.0")` through Maven Central; the Kotlin standard library is transitive. See [App integration](android-embedding.en.md) for repository configuration. The filenames below apply to local AAR and direct ELF integration.

| File | Contents |
| --- | --- |
| `pdn-engine-lite-VERSION.aar` | Java/Kotlin API, `libpdn.so`, `libproot-loader.so`, `libptyjni.so` |
| `pdn-engine-VERSION.aar` | Java/Kotlin API, `libpdn.so`, `libproot-loader.so`, `libptyjni.so` |
| `libpdn.so`, `libproot-loader.so` | PDN and loader ELF executables for direct packaging |
| `pdn`, `proot-loader` | Original ELF executables of the same version |

Import `pdn-engine-VERSION.aar`. The `pdn-engine-lite-VERSION.aar` filename is a compatibility alias: both files contain identical bytes, so choose one. Terminal sessions, input/output, resizing, and multiple sessions remain available; the host App supplies the terminal UI. Legacy `ProotLauncher` classes and methods remain for API compatibility, but calls that depend on the old pr-cli, such as `startSession()`, cannot run using this AAR alone. Use `PdnTerminal`, or supply the legacy native programs yourself. The repository's original App packages its legacy components separately.

Within the AAR, `classes.jar` contains the API, `jni/arm64-v8a/` contains native files, and the Manifest and Android metadata are merged during the App build. PDN and the loader are executables; `libptyjni.so` is an actual JNI shared library. The AAR includes neither an installed Linux distribution nor a terminal screen rendering component.

When importing a local AAR through Gradle, keep `extractNativeLibs=true` and `jniLibs.useLegacyPackaging=true` so Android extracts the executables into `nativeLibraryDir`. See the [App integration guide](android-embedding.en.md) for the complete configuration. The host provides program, data, cache, project paths, and its package name through `ProotHost` and the runtime constructor.

## Configuration

```kotlin
val configuration = PdnConfiguration(
    "root",
    "/workspace",
    listOf(PdnBind(extraDirectory, "/data")),
    mapOf("LANG" to "C.UTF-8")
)
val pdn = PdnRuntime(host, rootfsDirectory, projectDirectory, configuration)
val operations = PdnOperations(pdn)
```

Configuration copies the bind list and environment map and is immutable after construction. The account, guest working directory, additional binds, and guest environment apply to `login()`, `exec()`, and terminals using the same ProcessBuilder. Environment values are passed as separate argv entries, preserving spaces, quotes, and `$` literally.

The project directory is bound to `/workspace` by default; an explicit bind to that guest path replaces it. Passing a complete `PdnConfiguration` for one call replaces the runtime configuration. The legacy `user` argument overrides only the account, retaining the remaining settings. Runtime configuration does not replace a distribution's saved `pdn config` file.

## Optional execution policy

The stable SDK provides the following execution policy APIs.

A host can attach rules to an `exec()` or `login()` invocation. PRoot checks traced descendants, script interpreters and ELF dynamic loaders. No rules are configured by default.

```java
PdnExecPolicy policy = new PdnExecPolicy(Arrays.asList(
    PdnExecRule.onlyFrom("/usr/sbin/sshd", "/workspace"),
    PdnExecRule.deny("/usr/bin/example")
));
PdnConfiguration configuration = new PdnConfiguration(
    "root", "/workspace", Collections.emptyList(), Collections.emptyMap(), policy
);
ProcessBuilder builder = pdn.exec(
    "ubuntu", Arrays.asList("/usr/sbin/sshd", "-D"), configuration
);
```

Kotlin uses the same API:

```kotlin
val policy = PdnExecPolicy(listOf(PdnExecRule.onlyFrom("/usr/sbin/sshd", "/workspace")))
val configuration = PdnConfiguration("root", "/workspace", emptyList(), emptyMap(), policy)
val builder = pdn.exec("ubuntu", listOf("/usr/sbin/sshd", "-D"), configuration)
```

`onlyFrom` restricts the **guest working directory at startup**, matching exactly; subdirectories are not implicitly allowed. Multiple `onlyFrom` rules for the same program allow multiple directories. `deny` takes precedence. Paths must be normalized absolute paths of at most 512 UTF-8 bytes, with at most 128 rules per invocation. Lists are immutable and rules are passed from the host to the tracer, never read from guest environment variables or files. They are not persisted by `pdn config`.

Program, rule and directory paths use PRoot symlink and bind resolution, so aliases of the same target share rules. Each traced child execution checks its current directory. Rules also apply when a `login()` builder is used with PTY. Existing user overloads preserve the policy while replacing the account.

Refusal returns `EACCES` (typically shell status 126) and an `execution_denied` callback with code `policy_exec_denied`. Read `getProgram()`, `getWorkingDirectory()`, `getReason()`, `getRuleIndex()` and `getErrno()`; rule indices start at 1. `PdnResult.getDeniedExecutions()` reports the total. Events exclude full command arguments. A script may handle refusal and exit successfully, so inspect denial events or the count separately from the final outcome. Denying the startup shell returns `manager_error` with the policy error code.

This controls program startup, not file access, network operations, shell builtins or operations within interpreters. Renamed programs, explicitly invoking a loader and applets run internally by a shell are outside comprehensive blocking. It is not a security sandbox for untrusted code. Rules for `/bin/sh`, BusyBox or a shared loader affect every entry using the same target, including the PDN startup shell. Protect the rootfs and policy-related paths and use this feature for controlled command workflows.

### Restrict Linux command names

Configure multiple Linux command names together:

```java
PdnExecPolicy policy = new PdnExecPolicy(Arrays.asList(
    PdnExecRule.denyCommand("rm"),
    PdnExecRule.denyCommand("curl"),
    PdnExecRule.commandOnlyFrom("apk", "/workspace")
));
PdnConfiguration configuration = new PdnConfiguration(
    "root", "/workspace", Collections.emptyList(), Collections.emptyMap(), policy
);
ProcessBuilder builder = pdn.exec(
    "alpine", Arrays.asList("/bin/sh", "-c", "apk --version"), configuration
);
```

Kotlin uses the same `PdnExecRule.denyCommand("rm")` and `PdnExecRule.commandOnlyFrom("apk", "/workspace")` factories. Rules also apply to `login()` and terminal sessions using its builder.

Names match requested and resolved program filenames exactly and case-sensitively, regardless of installation directory. Explicit `busybox rm`, `toybox rm` and their applet entries also check the command name, so denying `rm` does not disable the shared BusyBox `/bin/sh`. Ordinary program arguments are not command names: denying `rm` does not affect `echo rm`. Names allow up to 128 ASCII letters, digits, underscores, dots, `+`, `@` and hyphens, but cannot start with a hyphen. Do not supply a complete shell expression.

Name and path rules can be combined. Deny takes precedence; matching directory permissions form a union and match exact directories. `getCommandName()` identifies the matched name on refusal. Name-based denial uses reason `command_denied`; a directory refusal remains `working_directory_denied`. Final counts and exit-outcome semantics are unchanged.

Name rules do not analyze script text or control shell builtins and interpreter operations. Recognized multicall entry names are `busybox` and `toybox`; renamed programs, unknown dispatchers and applets executed internally by a shell are outside comprehensive control. Use this for controlled command workflows, not as a security sandbox for untrusted code.

## Asynchronous tasks

Java can call the API directly:

```java
PdnTask task = operations.start(
    pdn.install("alpine"),
    new PdnListener() {
        @Override public void onEvent(PdnEvent event) {
        }
        @Override public void onComplete(PdnResult result) {
        }
        @Override public void onFailure(Exception failure) {
        }
    },
    120_000L,
    context.getMainExecutor()
);
```

`start()` submits work to a background thread and copies the ProcessBuilder command, environment, and working directory. `onStdout` and `onStderr` receive raw bytes. Events and output callbacks are delivered serially, in processing order, to the supplied Executor. Without an Executor, callbacks run on the worker thread. The operating system determines ordering between stdout and stderr.

`task.cancel()` requests cancellation, and `isDone()` checks completion. `await()` returns a `PdnResult` or throws `ExecutionException`; wait only on a background thread. A timeout in `await(timeout, unit)` does not cancel the task. A running timeout supplied to `start()` does cancel it.

Cancellation and running timeouts are reported through `PdnHostException`, using `host_operation_cancelled` and `host_operation_timeout` with a reason and suggestion. Cleanup first attempts SIGTERM so PRoot can stop and reap the guest, then forcibly terminates if needed. `await()` includes process cleanup and completion of the final callback.

The worker pool runs at most four tasks concurrently and queues at most 128. A full queue is reported through the failure callback. A cancelled queued task completes without starting a native process when a worker reaches it. The timeout starts at submission and includes time spent queued.

The Executor must run callbacks it accepts, and listeners must return; a callback already running can delay cancellation completion. Do not wait for the same task on its callback thread. If the Executor rejects a callback, failure notification falls back to the current processing thread. A nonzero exit after a Linux command starts is still delivered through `onComplete(PdnResult)`; Java exceptions alone do not establish guest success.

The original `operations.run(builder, listener)` remains synchronous, with callbacks on the calling thread.

## Resuming installation downloads

The parameters and return types of `install()` and `installAs()` are unchanged; no resume flag is needed. After an online download is interrupted or handled cancellation stops it, submit the same installation again with the same rootfs management directory and exact mirror URL to automatically attempt reusing cached bytes. Download progress events include existing cached bytes, so the UI should use the reported cumulative value. The host decides when to submit again; PDN does not retry automatically in the background.

The cache lives in `.pdn-downloads` under the rootfs management directory, keyed separately by the pinned SHA256 and mirror URL digest. Switching mirrors never splices bytes. Invalid Range responses, ignored Range requests or HTTP 416 trigger at most one restart from zero. Full-size and SHA256 verification are required before extraction; corrupt caches are removed and successful caches consumed. Ordinary extraction staging is still cleaned. ETag / If-Range is not supported. Query with `pdn.catalog().cache()` and clear with `pdn.clearCache()`; conflicting installation locks return an error. See [distribution management](pdn-distributions.en.md).

## Ordinary task input (stdin)

`start()` and synchronous `run()` close stdin immediately by default. Use `startInteractive()` to interact through a normal pipe, with the same timeout and callback Executor overloads.

```java
PdnTask task = operations.startInteractive(
    pdn.exec("alpine", Arrays.asList("/bin/sh", "-c", "cat")), listener);
task.writeStdin("hello\n");
task.writeStdin(new byte[]{65, 66, 67});
task.closeStdin();
// PdnResult result = task.await();
```

Java and Kotlin use the same methods. Strings are UTF-8 without an implicit newline; byte arrays are copied. Input can be queued before process startup or sent and closed from output callbacks. Never await the same task from its callback; call `await()` only on a worker thread. A successful write means queue acceptance, not that the guest has consumed the bytes.

Writes are sent in order. `closeStdin()` is nonblocking and idempotent: it drains accepted input and then closes the pipe to deliver EOF. Subsequent writes are rejected. `isStdinOpen()` is only a snapshot. Exit, cancellation and runtime timeout seal input and clean up the pipe.

Each write is limited to 64 KiB; queued and in-flight input together are limited to 256 KiB. Exceeding either limit rejects the entire write with `host_input_backpressure`. Split input into chunks and retry after the program continues reading, without a busy loop. Disabled input throws `host_input_disabled`; writes after close, exit or cancellation throw `host_input_closed`. These rejections are returned to the caller and do not automatically fail the task. Pipe write/close failures reach task `onFailure` and `await()` as `host_input_failed`.

A stdin pipe has no terminal line discipline, window size or terminal signals; use the PTY API below for nano and interactive shells. Raw ELF already inherits host stdin without new flags. Direct `.so` integrations own writes and closure through `Process.getOutputStream()`.

## Independent terminals

```java
PdnTerminalSession session = new PdnTerminal(pdn).start(
    pdn.login("alpine"), 24, 80,
    new PdnTerminalListener() {
        @Override public void onOutput(byte[] data) { }
        @Override public void onEvent(PdnEvent event) { }
        @Override public void onComplete(PdnResult result) { }
        @Override public void onFailure(Exception failure) { }
    }
);
session.resize(32, 96);
session.write("apk add nano\n".getBytes(StandardCharsets.UTF_8));
```

Each session owns its PID and PTY fd. The high-level terminal reads output and JSONL events and reports the final result after cleanup. Listeners run on that terminal's background monitoring thread; the host dispatches UI changes to its main thread. Multiple sessions do not overwrite each other's PID.

`write()` may write only part of the input; retry later if it returns zero. Loop to write an entire input buffer. `resize()` accepts rows and columns in the range 1–65535. PTY combines stdout and stderr into one byte stream; the host handles UTF-8 decoding across chunks and terminal rendering.

`poll()` returns null while running and a cached `PdnTerminalStatus` after exit. `waitFor()` waits for and reaps the child. Exit code and terminating signal are available separately, so a normal exit of zero is distinct from a running process. `waitFor(timeoutMillis)` returns null if the process has not exited before the timeout.

`terminate()` first sends SIGTERM, then SIGKILL if the process has not stopped after 500 ms. `close()` terminates, reaps, and closes the fd and can be called repeatedly. Input, reads, and resize throw after the session closes. A process in an uninterruptible kernel wait can delay reaping; run close operations on a background thread. The host closes tasks and sessions when their Activity, Service, or workspace ends.

PRoot, loader, and guest shell startup failures use the classification, message, and suggestion in `PdnResult`. Host failures in PTY creation, exec, and I/O use `PdnTerminalException`, with the operation, actual errno, and suggestion; failures are not silently converted to null.

To read PTY yourself, use `PdnTerminalSession.start(builder, rows, cols)`. A positive read result is a byte count, -1 is a PTY hangup, and zero means no data currently available or EOF. Use `poll()` to distinguish exit, and drain remaining output afterward. Do not read the same fd concurrently with high-level `PdnTerminal`. New sessions use the complete `ProcessBuilder.environment()`; clearing it really removes inherited variables.

## Installation aliases and independent instances

```kotlin
val operation = pdn.installAs("alpine", "ai-python", mirror = "official")
```

```java
ProcessBuilder operation = pdn.installAs("alpine", "ai-python");
ProcessBuilder offline = pdn.installAs("alpine", "ai-node", null, archiveFile);
```

Like `install()`, this returns a ProcessBuilder for execution through the existing operation API. The third and fourth arguments select a mirror or a pinned-version local archive and are mutually exclusive. Subsequent exec, login, backup, and remove operations use the instance name. Rootfs data is independent between instances; explicitly bound shared project directories remain shared.

Metadata lives in `.pdn-instance` inside the rootfs. Installation publishes only after writing metadata in the staging directory. Restore preserves known source versions and digests and generates a new ID, name, and timestamp. Invalid metadata makes `list --json` return `instance_metadata_invalid` without partial JSON. A metadata write failure returns `instance_metadata_failed` and rolls back the staging directory. The guest can edit metadata, so it must not be treated as a security identity or authorization record.

For custom rootfs archives, `PdnRuntime` returns a `ProcessBuilder` from `installCustomArchive(alias, file)`, `installCustomUrl(alias, url)` or `installCustomFromStdin(alias)`. Each accepts an optional final `sha256` string (64 hexadecimal digits).

For OCI/Docker images, these `PdnRuntime` methods return a `ProcessBuilder`.

- `installOciImage(alias, image, mirror = null)` pulls from Registry v2 via an optional mirror host or URL.
- `installOciArchive(alias, archive)` reads a `docker save` or OCI layout tar from a `File`.
- `installOciFromStdin(alias)` reads the same archive formats from stdin.

## Clone and rename

```kotlin
val copy = pdn.clone("ai-python", "ai-python-test")
val rename = pdn.rename("ai-python-test", "workspace-python")
```

```java
ProcessBuilder copy = pdn.clone("ai-python", "ai-python-test");
ProcessBuilder rename = pdn.rename("ai-python-test", "workspace-python");
```

Execute these builders through the existing operation API; they use the same event and result protocol. Clone creates a new ID and timestamp, sets source to `clone`, and preserves known versions and digests. A legacy instance can produce a clone with null provenance fields. Rename retains the ID, timestamp, and source; a legacy rootfs may continue to have no metadata. Name conflicts are case insensitive, and a rename that only changes case is allowed.

Active sessions or an existing management lock return `operation_busy`. Clone follows the portable backup rules and needs space for a temporary archive and the complete target rootfs. Rename moves the directory and migrates its own host absolute links, `.l2s` backing paths, and binds within the rootfs. External project binds stay shared; environment strings and ordinary file contents are not rewritten. Ordinary failures and SIGINT/SIGTERM roll back before publication. Failed rollback reports `rollback_failed` and preserves recovery snapshots; follow the suggestion to inspect them. SIGKILL and power-loss recovery remain future work.

## Distributions and mirrors

```java
PdnCatalog catalog = pdn.catalog();
List<PdnDistributionInfo> available = catalog.available();
List<PdnDistributionInfo> installed = catalog.installed();
List<PdnMirrorInfo> mirrors = catalog.mirrors("debian");
```

Queries are synchronous; run them on a background thread in a GUI. Returned lists and entries are immutable. Available distributions provide a name, pinned version, architecture, and download size in bytes. Installed entries provide the name and rootfs path; `getInstance()` returns optional immutable `PdnInstanceInfo`. This includes the stable ID, instance name, distribution and version, architecture, source, source URL, archive SHA256, and creation time in Unix seconds. Legacy rootfs entries have null instance information and are never modified by queries. Restored or cloned instances with unknown provenance can retain null fields; historical versions are not inferred from the current download catalog.

Mirror entries provide the distribution, mirror name, base URL, full archive URL, priority, and official-source flag. Priority is the built-in fallback order, not a live speed ranking.

Queries use version 1 JSON envelopes from native `list --json`, `list --available --json`, and `mirrors [NAME] --json`. JSONL events remain on a separate channel. Invalid format, UTF-8, types, version, or size throws `host_catalog_protocol`. Native query failures throw `PdnQueryException`; `getResult()` retains the native cause and suggestion.

## Integration notes

The standard and lite AAR files are identical and retain all terminal APIs. Local AAR imports require the Kotlin standard library; Maven integration brings it transitively. R8 is supported with Android's default optimization and JNI rules; retaining the entire SDK is unnecessary. Terminal rendering widgets and an automatic background service are not provided. See the [AAR example](../examples/aar-probe/README.en.md).

## Download caches

Use typed queries to display cache usage and the existing task/event APIs to clear it. Queries are synchronous; call them on a worker thread and confirm deletion in the UI.

```java
PdnDownloadCacheInfo cache = pdn.catalog().cache();
long bytes = cache.getTotalBytes();
List<PdnDownloadCacheEntry> entries = cache.getEntries();
PdnDownloadCacheInfo alpine = pdn.catalog().cache("alpine");
PdnTask task = operations.start(pdn.clearCache("alpine"), listener);
```

`pdn.cache()` / `cache("alpine")` returns a JSON-query `ProcessBuilder`; `pdn.clearCache()` clears all download partials with recognized filenames. Snapshots and entries are immutable. Entries expose `getId()`, `getDistro()`, `getMirror()`, `getBytes()`, `getTotal()` and `getUpdatedAt()` (Unix seconds); unknown source fields may be null. Size does not establish checksum validity.

## Android document picker, descriptors and streams

`pdn.documents()` provides synchronous `install`, `installAs`, `installCustom`, `restore` and `backup` methods for Java/Kotlin. Inputs accept `InputStream`, `ParcelFileDescriptor`, or a `ContentResolver` plus `Uri`. Backup accepts an `OutputStream`, descriptor, or resolver plus URI. The host opens `ACTION_OPEN_DOCUMENT` for input and `ACTION_CREATE_DOCUMENT` for a new backup, retaining appropriate URI access. PDN does not launch the picker UI.

```java
PdnDocuments documents = pdn.documents();
PdnResult installed = documents.installAs("alpine", "workspace", resolver, inputUri, listener);
PdnResult saved = documents.backup("workspace", resolver, outputUri, listener);
PdnResult restored = documents.restore("workspace-copy", resolver, backupUri, listener);
```

Call these blocking methods on a worker thread; listeners run on that thread. Native events and stdout/stderr are forwarded. `onComplete` follows transfer and staging cleanup. Host/I/O failures are thrown and do not automatically call `onFailure`; native failures return an unsuccessful `PdnResult`. A native result event only finishes the native archive stage; use the return value or completion callback for the entire export.

```java
try (ParcelFileDescriptor fd = resolver.openFileDescriptor(inputUri, "r")) {
    PdnResult result = documents.restore("workspace-copy", fd, listener);
}
```

Descriptors are duplicated and only the duplicate is closed; both share the current offset. Caller-supplied streams remain open, while URI streams are owned by the SDK. Transfer starts at the current position. Keep resources valid and avoid concurrent access. Thread interruption cancels transfer/native execution, but a provider ignoring interrupts may block cancellation until it returns. These methods do not return `PdnTask`.

The synchronous `PdnDocuments.installOci(alias, input, listener)` overloads accept an `InputStream` or `ParcelFileDescriptor`. For a document URI, call `installOci(alias, resolver, uri, listener)`. All three return `PdnResult`.

Input is staged in private cache before native processing. For all three input types, `installCustom(alias, input, listener)` accepts an optional `sha256` before `listener`. For a URI, pass `resolver, uri` in place of `input`. Backup completes a private archive before opening a URI destination. Reserve extra private cache space for a complete archive. Staging is removed on completion, failure and handled interruption; SIGKILL/power-loss recovery is not implemented.

`host_document_io_failed` covers document access, provider, storage and stream failures. Failed or interrupted export may leave a partial output document; cross-provider transactional rollback is unavailable. Create a new output document and delete incomplete output before retrying. Shared storage/SD cards can hold archives and backups, but this does not make them suitable rootfs installation locations.

## Interrupted installation cleanup API

```java
PdnRecoveryInfo info = pdn.catalog().recovery();
List<PdnRecoveryEntry> entries = info.getEntries();
PdnTask task = operations.start(pdn.clearRecovery(selectedId), listener);
```

Query synchronously on a worker thread. `pdn.recovery()` builds the JSON query; `pdn.clearRecovery()` cleans all provably interrupted native install, restore or clone staging, or accepts one ID. Obtain UI confirmation before starting cleanup. Immutable entries expose directory, ID, target, phase, PID, process start ticks, boot ID, creation time, status and reason; unknown fields are null. Start ticks are not Unix time; creation time is Unix seconds.

`isInterrupted()` describes the installation identity check only. Cleanup rechecks locks, directories and sessions and can return operation_busy or recovery_unsafe. Unknown records remain untouched. This does not restore task events/sessions or recover rename or document-picker private staging. See [distribution management](pdn-distributions.en.md#interrupted-installation-checks-and-cleanup).
