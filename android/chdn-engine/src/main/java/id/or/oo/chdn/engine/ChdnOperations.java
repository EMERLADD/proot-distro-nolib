package id.or.oo.chdn.engine;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.Arrays;
import java.util.ArrayList;
import java.util.Objects;
import java.util.UUID;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONObject;
import org.json.JSONException;
import org.json.JSONTokener;

public final class ChdnOperations {
    private static final int MAX_LINE = 16384;
    private static final int MAX_RECORDS = 10000;
    private static final long MAX_BYTES = 8L * 1024 * 1024;
    private final ChdnRuntime runtime;
    private final ProcessStarter starter;
    interface ProcessStarter { Process start(ProcessBuilder builder) throws IOException; }
    public ChdnOperations(ChdnRuntime runtime) { this(runtime, ProcessBuilder::start); }
    ChdnOperations(ChdnRuntime runtime, ProcessStarter starter) {
        this.runtime = Objects.requireNonNull(runtime);
        this.starter = Objects.requireNonNull(starter);
    }
    private static ChdnHostException hostFailure(String code, String message, String suggestion, Throwable cause) {
        return new ChdnHostException(code, message, suggestion, cause);
    }

    public ChdnTask start(ProcessBuilder builder, ChdnListener listener) {
        return start(builder, listener, 0, null);
    }

    public ChdnTask start(ProcessBuilder builder, ChdnListener listener, java.util.concurrent.Executor callbackExecutor) {
        return start(builder, listener, 0, callbackExecutor);
    }

    public ChdnTask start(ProcessBuilder builder, ChdnListener listener, long timeoutMillis) {
        return start(builder, listener, timeoutMillis, null);
    }

    public ChdnTask start(ProcessBuilder builder, ChdnListener listener, long timeoutMillis, java.util.concurrent.Executor callbackExecutor) {
        return start(builder, listener, timeoutMillis, callbackExecutor, ChdnTask.workers());
    }

    ChdnTask start(ProcessBuilder builder, ChdnListener listener, long timeoutMillis,
            java.util.concurrent.Executor callbackExecutor, java.util.concurrent.Executor workerExecutor) {
        Objects.requireNonNull(listener);
        return new ChdnTask(this, copyBuilder(builder), listener, timeoutMillis, callbackExecutor, Objects.requireNonNull(workerExecutor));
    }

    public ChdnTask startInteractive(ProcessBuilder builder, ChdnListener listener) {
        return startInteractive(builder, listener, 0, null);
    }
    public ChdnTask startInteractive(ProcessBuilder builder, ChdnListener listener, java.util.concurrent.Executor callbackExecutor) {
        return startInteractive(builder, listener, 0, callbackExecutor);
    }
    public ChdnTask startInteractive(ProcessBuilder builder, ChdnListener listener, long timeoutMillis) {
        return startInteractive(builder, listener, timeoutMillis, null);
    }
    public ChdnTask startInteractive(ProcessBuilder builder, ChdnListener listener, long timeoutMillis, java.util.concurrent.Executor callbackExecutor) {
        return startInteractive(builder, listener, timeoutMillis, callbackExecutor, ChdnTask.workers());
    }
    ChdnTask startInteractive(ProcessBuilder builder, ChdnListener listener, long timeoutMillis,
            java.util.concurrent.Executor callbackExecutor, java.util.concurrent.Executor workerExecutor) {
        return new ChdnTask(this, copyBuilder(builder), Objects.requireNonNull(listener), timeoutMillis,
                callbackExecutor, Objects.requireNonNull(workerExecutor), true);
    }

    private static ProcessBuilder copyBuilder(ProcessBuilder original) {
        Objects.requireNonNull(original);
        if (original.redirectErrorStream() || original.redirectInput() != ProcessBuilder.Redirect.PIPE
                || original.redirectOutput() != ProcessBuilder.Redirect.PIPE
                || original.redirectError() != ProcessBuilder.Redirect.PIPE) {
            throw new IllegalArgumentException("Operation streams must use separate PIPE redirects");
        }
        ProcessBuilder builder = new ProcessBuilder(new ArrayList<>(original.command()));
        builder.directory(original.directory());
        builder.environment().clear();
        builder.environment().putAll(original.environment());
        return builder;
    }

    public ChdnResult run(ProcessBuilder original, ChdnListener listener) throws IOException, InterruptedException {
        return run(original, listener, null);
    }

    ChdnResult run(ProcessBuilder original, ChdnListener listener, ChdnTaskInput input) throws IOException, InterruptedException {
        Objects.requireNonNull(listener);
        ProcessBuilder builder = copyBuilder(original);
        File cache = new File(runtime.environment().get("TMPDIR"));
        try {
            if (!cache.isDirectory() && !cache.mkdirs()) throw new IOException("Cannot prepare operation cache");
        } catch (IOException | SecurityException failure) {
            throw hostFailure("host_cache_failed", "Cannot prepare operation cache",
                    "Check that the operation cache path is a writable directory", failure);
        }
        File file;
        try {
            file = Files.createTempFile(cache.toPath(), "chdn-events-", ".jsonl",
                    PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rw-------"))).toFile();
        } catch (IOException | SecurityException failure) {
            throw hostFailure("host_event_channel_failed", "Cannot create operation event channel",
                    "Check cache permissions and available storage", failure);
        }
        String id = UUID.randomUUID().toString();
        runtime.attachEvents(builder, file, id);
        Process process = null;
        Thread stdout = null;
        Thread stderr = null;
        BlockingQueue<Chunk> queue = new ArrayBlockingQueue<>(32);
        Throwable primaryFailure = null;
        RandomAccessFile events = null;
        try {
            try { events = new RandomAccessFile(file, "r"); }
            catch (IOException | SecurityException failure) {
                throw hostFailure("host_event_channel_failed", "Cannot open operation event channel",
                        "Check cache permissions and available storage", failure);
            }
            try { process = starter.start(builder); }
            catch (IOException | SecurityException failure) {
                throw hostFailure("host_process_start_failed", "Cannot start operation process",
                        "Check that the native executable exists and can be executed", failure);
            }
            try { if (input == null) process.getOutputStream().close(); }
            catch (IOException failure) {
                throw hostFailure("host_output_failed", "Cannot close operation input stream",
                        "Retry the operation and check the native process", failure);
            }
            stdout = reader(process, process.getInputStream(), false, queue);
            stderr = reader(process, process.getErrorStream(), true, queue);
            if (input != null) input.attach(process);
            Tail tail = new Tail(id, events);
            int completedStreams = 0;
            long drainDeadline = 0;
            while (process.isAlive() || completedStreams < 2 || !queue.isEmpty()) {
                if (input != null) input.check();
                if (!process.isAlive()) {
                    if (drainDeadline == 0) drainDeadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(2);
                    if (queue.isEmpty() && System.nanoTime() > drainDeadline) throw hostFailure("host_output_failed", "Operation streams did not finish after process exit",
                            "Retry the operation and check for stalled output readers", null);
                }
                long deliveryStart = System.nanoTime();
                tail.read(listener);
                if (drainDeadline != 0) drainDeadline += System.nanoTime() - deliveryStart;
                Chunk chunk = queue.poll(10, TimeUnit.MILLISECONDS);
                if (chunk != null) {
                    if (chunk.failure != null) throw chunk.failure;
                    if (chunk.bytes == null) completedStreams++;
                    else {
                        deliveryStart = System.nanoTime();
                        if (chunk.stderr) listener.onStderr(chunk.bytes);
                        else listener.onStdout(chunk.bytes);
                        if (drainDeadline != 0) drainDeadline += System.nanoTime() - deliveryStart;
                    }
                }
            }
            int status = process.waitFor();
            if (input != null) input.check();
            tail.read(listener);
            ChdnResult result = new ChdnResult(id, status, tail.finalEvent(status));
            listener.onComplete(result);
            return result;
        } catch (IOException | InterruptedException | RuntimeException | Error failure) {
            primaryFailure = failure;
            if (failure instanceof InterruptedException) Thread.currentThread().interrupt();
            throw failure;
        } finally {
            if (input != null) input.end();
            Throwable cleanupFailure = cleanup(process, stdout, stderr);
            if (input != null) {
                try { input.join(); input.check(); }
                catch (ChdnHostException failure) {
                    if (cleanupFailure == null) cleanupFailure = failure;
                    else cleanupFailure.addSuppressed(failure);
                }
            }
            if (events != null) {
                try { events.close(); }
                catch (IOException | SecurityException failure) {
                    if (cleanupFailure == null) cleanupFailure = failure;
                    else cleanupFailure.addSuppressed(failure);
                }
            }
            try { Files.deleteIfExists(file.toPath()); }
            catch (IOException | SecurityException failure) {
                if (cleanupFailure == null) cleanupFailure = failure;
                else cleanupFailure.addSuppressed(failure);
            }
            if (cleanupFailure != null) {
                ChdnHostException structured = cleanupFailure instanceof ChdnHostException ? (ChdnHostException) cleanupFailure : hostFailure("host_cleanup_failed", "Cannot clean up operation resources",
                        "Check cache permissions and retry after stopping the native process", cleanupFailure);
                if (primaryFailure == null) throw structured;
                if (primaryFailure != structured) primaryFailure.addSuppressed(structured);
            }
        }
    }

    private static Thread reader(Process process, InputStream input, boolean stderr, BlockingQueue<Chunk> queue) {
        Thread thread = new Thread(() -> {
            try {
                byte[] buffer = new byte[8192];
                while (true) {
                    int available = input.available();
                    if (available == 0) {
                        if (!process.isAlive()) {
                            if (input.available() == 0) break;
                            continue;
                        }
                        process.waitFor(10, TimeUnit.MILLISECONDS);
                        continue;
                    }
                    int size = input.read(buffer, 0, Math.min(buffer.length, available));
                    if (size == -1) break;
                    queue.put(new Chunk(stderr, Arrays.copyOf(buffer, size), null));
                }
                queue.put(new Chunk(stderr, null, null));
            } catch (IOException failure) {
                try { queue.put(new Chunk(stderr, null, hostFailure("host_output_failed", "Cannot read operation stream",
                        "Retry the operation and check the native process output", failure))); }
                catch (InterruptedException interrupted) { Thread.currentThread().interrupt(); }
            } catch (InterruptedException interrupted) {
                Thread.currentThread().interrupt();
            }
        }, stderr ? "chdn-stderr" : "chdn-stdout");
        thread.setDaemon(true);
        thread.start();
        return thread;
    }

    private static IOException cleanup(Process process, Thread stdout, Thread stderr) {
        boolean interrupted = Thread.interrupted();
        IOException failure = null;
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(2);
        if (process != null) {
            if (process.isAlive()) {
                process.destroy();
                long gracefulDeadline = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(500);
                while (process.isAlive() && System.nanoTime() < gracefulDeadline) {
                    try { process.waitFor(50, TimeUnit.MILLISECONDS); }
                    catch (InterruptedException ignored) { interrupted = true; }
                }
                if (process.isAlive()) process.destroyForcibly();
            }
            while (process.isAlive() && System.nanoTime() < deadline) {
                try { process.waitFor(50, TimeUnit.MILLISECONDS); }
                catch (InterruptedException ignored) { interrupted = true; }
            }
            if (process.isAlive()) failure = new IOException("Operation process did not stop during cleanup");
        }
        for (Thread thread : new Thread[]{stdout, stderr}) {
            if (thread != null) thread.interrupt();
        }
        Thread closer = null;
        AtomicReference<IOException> closeFailure = new AtomicReference<>();
        if (process != null) {
            Process target = process;
            closer = new Thread(() -> {
                try { target.getInputStream().close(); } catch (IOException caught) { recordCloseFailure(closeFailure, caught); }
                try { target.getErrorStream().close(); } catch (IOException caught) { recordCloseFailure(closeFailure, caught); }
                try { target.getOutputStream().close(); } catch (IOException caught) { recordCloseFailure(closeFailure, caught); }
            }, "chdn-stream-cleanup");
            closer.setDaemon(true);
            closer.start();
        }
        deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(2);
        for (Thread thread : new Thread[]{stdout, stderr, closer}) {
            if (thread == null) continue;
            while (thread.isAlive() && System.nanoTime() < deadline) {
                try { thread.join(50); }
                catch (InterruptedException ignored) { interrupted = true; }
            }
            if (thread.isAlive()) failure = new IOException("Operation streams did not stop during cleanup");
        }
        IOException closing = closeFailure.get();
        if (failure == null) failure = closing;
        else if (closing != null) failure.addSuppressed(closing);
        if (interrupted) Thread.currentThread().interrupt();
        return failure;
    }

    private static void recordCloseFailure(AtomicReference<IOException> failures, IOException failure) {
        IOException existing = failures.get();
        if (existing == null) failures.set(failure);
        else existing.addSuppressed(failure);
    }

    private static final class Chunk {
        final boolean stderr;
        final byte[] bytes;
        final IOException failure;
        Chunk(boolean stderr, byte[] bytes, IOException failure) {
            this.stderr = stderr;
            this.bytes = bytes;
            this.failure = failure;
        }
    }

    static final class Tail {
        final String id;
        final RandomAccessFile file;
        final ByteArrayOutputStream line = new ByteArrayOutputStream();
        long sequence;
        String operation;
        ChdnEvent result;
        boolean invalid;
        Tail(String id, RandomAccessFile file) { this.id = id; this.file = file; }
        void read(ChdnListener listener) throws IOException {
            if (invalid) return;
            if (length() < position() || length() > MAX_BYTES) { invalid = true; return; }
            byte[] buffer = new byte[4096];
            long remaining = length() - position();
            while (remaining > 0) {
                int size = readBytes(buffer, (int) Math.min(buffer.length, remaining));
                if (size == -1) { invalid = true; return; }
                remaining -= size;
                for (int index = 0; index < size; index++) {
                    int value = buffer[index] & 255;
                    if (value == '\n') {
                        ChdnEvent event;
                        try { event = parse(); }
                        catch (Exception failure) { invalid = true; return; }
                        line.reset();
                        listener.onEvent(event);
                    } else {
                        if (line.size() >= MAX_LINE) { invalid = true; return; }
                        line.write(value);
                    }
                }
            }
        }

        long length() throws IOException {
            try { return file.length(); }
            catch (IOException failure) { throw channelFailure(failure); }
        }
        long position() throws IOException {
            try { return file.getFilePointer(); }
            catch (IOException failure) { throw channelFailure(failure); }
        }
        int readBytes(byte[] buffer, int size) throws IOException {
            try { return file.read(buffer, 0, size); }
            catch (IOException failure) { throw channelFailure(failure); }
        }
        ChdnHostException channelFailure(IOException failure) {
            return hostFailure("host_event_channel_failed", "Cannot read operation event channel",
                    "Check cache permissions and available storage", failure);
        }

        ChdnEvent parse() throws CharacterCodingException, JSONException {
            String json = StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                    .onUnmappableCharacter(CodingErrorAction.REPORT).decode(ByteBuffer.wrap(line.toByteArray())).toString();
            ChdnJson.validate(json);
            JSONTokener parser = new JSONTokener(json);
            JSONObject data = new JSONObject(parser);
            if (parser.nextClean() != 0) fail();
            if (integer(data, "version") != 1 || !id.equals(string(data, "operation_id"))) fail();
            long next = integer(data, "sequence");
            if (next != sequence + 1 || next > MAX_RECORDS || result != null) fail();
            String op = string(data, "operation");
            if (op.isEmpty() || (operation != null && !operation.equals(op))) fail();
            String type = string(data, "type");
            if (!("started".equals(type) || "stage".equals(type) || "progress".equals(type)
                    || "error".equals(type) || "execution_denied".equals(type) || "result".equals(type))) fail();
            if ((sequence == 0) != "started".equals(type)) fail();
            for (String key : new String[]{"stage", "code", "message", "suggestion", "outcome", "program", "cwd", "reason", "command"}) {
                if (data.has(key)) string(data, key);
            }
            for (String key : new String[]{"current", "total"}) {
                if (data.has(key) && integer(data, key) < -1) fail();
            }
            for (String key : new String[]{"percent", "exit_code", "guest_exit_code", "guest_signal", "signal"}) {
                if (data.has(key)) {
                    long number = integer(data, key);
                    if (number < 0 || number > ("percent".equals(key) ? 100 : 255)) fail();
                }
            }
            if ("stage".equals(type) && string(data, "stage").isEmpty()) fail();
            if ("progress".equals(type)) {
                if (integer(data, "current") < 0 || integer(data, "total") < -1) fail();
                if (data.has("percent") && integer(data, "total") <= 0) fail();
            }
            if ("error".equals(type)) {
                if (string(data, "code").isEmpty() || string(data, "message").isEmpty()
                        || string(data, "suggestion").isEmpty()) fail();
            }
            if ("execution_denied".equals(type)) {
                if (!"policy_exec_denied".equals(string(data, "code")) || !string(data, "program").startsWith("/")
                        || !string(data, "cwd").startsWith("/") || integer(data, "rule_index") < 1
                        || integer(data, "rule_index") > 128 || integer(data, "errno") != 13
                        || !("program_denied".equals(string(data, "reason"))
                             || "command_denied".equals(string(data, "reason"))
                             || "working_directory_denied".equals(string(data, "reason")))
                        || string(data, "message").isEmpty() || string(data, "suggestion").isEmpty()) fail();
            }
            if (data.has("command") && !string(data, "command").matches("[A-Za-z0-9_.+@][A-Za-z0-9_.+@-]{0,127}"))
                throw new IllegalArgumentException("Invalid command name");
            if (data.has("denied_executions") && integer(data, "denied_executions") < 0) fail();
            if (data.has("signal") && integer(data, "signal") == 0) fail();
            ChdnEvent event = new ChdnEvent(data);
            if ("result".equals(type)) {
                String outcome = string(data, "outcome");
                long status = integer(data, "exit_code");
                if (status < 0 || status > 255 || !("success".equals(outcome) || "manager_error".equals(outcome)
                        || "guest_exit".equals(outcome) || "cancelled".equals(outcome))) fail();
                if ("success".equals(outcome) && (status != 0 || (event.getGuestExitCode() != null
                        && event.getGuestExitCode() != 0) || event.getGuestSignal() != null)) fail();
                if (("manager_error".equals(outcome) || "cancelled".equals(outcome)) && status == 0) fail();
                if (event.getGuestSignal() != null && event.getGuestSignal() == 0) fail();
                if (event.getGuestExitCode() != null && event.getGuestSignal() != null) fail();
                result = event;
            }
            sequence = next;
            operation = op;
            return event;
        }
        ChdnEvent finalEvent(int status) {
            return invalid || line.size() != 0 || result == null || result.getExitCode() != status ? null : result;
        }
        static String string(JSONObject data, String key) {
            Object value = data.opt(key);
            if (!(value instanceof String)) fail();
            return (String) value;
        }
        static long integer(JSONObject data, String key) {
            Object value = data.opt(key);
            if (!(value instanceof Integer || value instanceof Long)) fail();
            return ((Number) value).longValue();
        }
        static void fail() { throw new IllegalArgumentException("Invalid operation event"); }
    }
}
