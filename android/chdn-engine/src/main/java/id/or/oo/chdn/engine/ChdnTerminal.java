package id.or.oo.chdn.engine;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.file.Files;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Objects;
import java.util.UUID;

public final class ChdnTerminal {
    private final ChdnRuntime runtime;
    private final ChdnTerminalSession.Bridge bridge;
    public ChdnTerminal(ChdnRuntime runtime) { this(runtime, ChdnTerminalSession.NATIVE); }
    ChdnTerminal(ChdnRuntime runtime, ChdnTerminalSession.Bridge bridge) {
        this.runtime = Objects.requireNonNull(runtime);
        this.bridge = Objects.requireNonNull(bridge);
    }
    public ChdnTerminalSession start(ProcessBuilder original, int rows, int cols, ChdnTerminalListener listener) throws IOException {
        Objects.requireNonNull(listener);
        ProcessBuilder builder = copy(original);
        ChdnTerminalSession.dimensions(rows, cols);
        File file = null;
        RandomAccessFile events = null;
        ChdnTerminalSession session = null;
        try {
            File cache = new File(runtime.environment().get("TMPDIR"));
            if (!cache.isDirectory() && !cache.mkdirs()) throw new IOException("Cannot prepare terminal cache");
            file = Files.createTempFile(cache.toPath(), "chdn-terminal-", ".jsonl",
                    PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rw-------"))).toFile();
            events = new RandomAccessFile(file, "r");
            String id = UUID.randomUUID().toString();
            runtime.attachEvents(builder, file, id);
            session = ChdnTerminalSession.start(builder, rows, cols, bridge);
            ChdnTerminalSession target = session;
            File channel = file;
            RandomAccessFile input = events;
            Thread worker = new Thread(() -> monitor(target, channel, input, id, listener), "chdn-terminal");
            worker.setDaemon(true);
            worker.start();
            return session;
        } catch (Throwable failure) {
            if (session != null) try { session.close(); } catch (IOException cleanup) { failure.addSuppressed(cleanup); }
            if (events != null) try { events.close(); } catch (IOException cleanup) { failure.addSuppressed(cleanup); }
            if (file != null) try { Files.deleteIfExists(file.toPath()); } catch (IOException cleanup) { failure.addSuppressed(cleanup); }
            Exception structured = failure instanceof ChdnTerminalException ? (ChdnTerminalException) failure : new ChdnHostException(
                    "host_terminal_start_failed", "Cannot start terminal", "Check native executable and writable cache paths", failure);
            listener.onFailure(structured);
            if (structured instanceof IOException) throw (IOException) structured;
            throw new IOException(structured);
        }
    }
    private static ProcessBuilder copy(ProcessBuilder original) {
        Objects.requireNonNull(original);
        if (original.redirectInput() != ProcessBuilder.Redirect.PIPE || original.redirectOutput() != ProcessBuilder.Redirect.PIPE
                || original.redirectError() != ProcessBuilder.Redirect.PIPE || original.redirectErrorStream())
            throw new IllegalArgumentException("Terminal streams must use PIPE redirects");
        ProcessBuilder builder = new ProcessBuilder(new ArrayList<>(original.command()));
        builder.directory(original.directory());
        builder.environment().clear();
        builder.environment().putAll(original.environment());
        return builder;
    }
    private static void monitor(ChdnTerminalSession session, File channel, RandomAccessFile input, String id, ChdnTerminalListener listener) {
        Exception failure = null;
        ChdnResult result = null;
        ChdnOperations.Tail tail = new ChdnOperations.Tail(id, input);
        ChdnListener events = new ChdnListener() { @Override public void onEvent(ChdnEvent event) { listener.onEvent(event); } };
        try {
            byte[] buffer = new byte[8192];
            ChdnTerminalStatus status;
            while (true) {
                tail.read(events);
                int count;
                synchronized (session) { count = session.isClosed() ? -1 : session.read(buffer); }
                if (count > 0) listener.onOutput(Arrays.copyOf(buffer, count));
                status = session.poll();
                if (status != null && count <= 0) {
                    synchronized (session) { count = session.isClosed() ? -1 : session.read(buffer); }
                    if (count <= 0) break;
                    listener.onOutput(Arrays.copyOf(buffer, count));
                }
                if (count <= 0) Thread.sleep(10);
            }
            tail.read(events);
            int exit = status.getExitCode() == null ? 128 + status.getSignal() : status.getExitCode();
            result = new ChdnResult(id, exit, tail.finalEvent(exit));
        } catch (Throwable caught) {
            failure = caught instanceof Exception ? (Exception) caught : new ChdnHostException("host_terminal_callback_failed",
                    "Terminal callback failed", "Check the terminal listener implementation", caught);
            if (caught instanceof InterruptedException) Thread.currentThread().interrupt();
        } finally {
            try { session.close(); } catch (IOException caught) { failure = combine(failure, caught); }
            try { input.close(); } catch (IOException caught) { failure = combine(failure, caught); }
            try { Files.deleteIfExists(channel.toPath()); } catch (IOException caught) { failure = combine(failure, caught); }
        }
        if (failure == null) listener.onComplete(result);
        else listener.onFailure(failure);
    }
    private static Exception combine(Exception primary, Exception cleanup) {
        if (primary == null) return new ChdnHostException("host_terminal_cleanup_failed", "Cannot clean up terminal resources",
                "Check terminal process and cache permissions", cleanup);
        primary.addSuppressed(cleanup);
        return primary;
    }
}
