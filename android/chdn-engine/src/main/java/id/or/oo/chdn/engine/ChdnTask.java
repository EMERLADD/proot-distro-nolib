package id.or.oo.chdn.engine;

import java.util.Objects;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Executor;
import java.util.concurrent.Executors;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.FutureTask;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.concurrent.atomic.AtomicInteger;

public final class ChdnTask {
    private static final ThreadPoolExecutor WORKERS = new ThreadPoolExecutor(4, 4, 0, TimeUnit.MILLISECONDS,
            new ArrayBlockingQueue<>(128), runnable -> daemon(runnable, "chdn-operation"), new ThreadPoolExecutor.AbortPolicy());
    private static final Executor COMPLETIONS = Executors.newFixedThreadPool(2, runnable -> daemon(runnable, "chdn-completion"));
    private static final ScheduledThreadPoolExecutor TIMER = new ScheduledThreadPoolExecutor(1, runnable -> daemon(runnable, "chdn-timeout"));
    static { TIMER.setRemoveOnCancelPolicy(true); }
    private final ChdnOperations operations;
    private final ProcessBuilder builder;
    private final ChdnListener listener;
    private final Executor callbacks;
    private final ChdnTaskInput input;
    private final CountDownLatch completed = new CountDownLatch(1);
    private final Runnable command = this::execute;
    private Thread worker;
    private boolean finishing;
    private ChdnHostException stopped;
    private ScheduledFuture<?> timeout;
    private ChdnResult result;
    private Exception failure;

    ChdnTask(ChdnOperations operations, ProcessBuilder builder, ChdnListener listener, long timeoutMillis, Executor callbacks, Executor workers) {
        this(operations, builder, listener, timeoutMillis, callbacks, workers, false);
    }

    ChdnTask(ChdnOperations operations, ProcessBuilder builder, ChdnListener listener, long timeoutMillis, Executor callbacks, Executor workers, boolean interactive) {
        this.operations = operations;
        this.builder = builder;
        this.listener = Objects.requireNonNull(listener);
        this.callbacks = callbacks;
        this.input = interactive ? new ChdnTaskInput() : null;
        if (timeoutMillis < 0) throw new IllegalArgumentException("Timeout cannot be negative");
        if (timeoutMillis > 0) timeout = TIMER.schedule(() -> stop(true), timeoutMillis, TimeUnit.MILLISECONDS);
        try { workers.execute(command); }
        catch (RuntimeException rejected) { finishBeforeStart(rejected); return; }
        // A short timeout can fire before execute() enqueues the command.
        if (isCancelled()) finishIfQueued();
    }

    static Executor workers() { return WORKERS; }

    private static Thread daemon(Runnable runnable, String name) {
        Thread thread = new Thread(runnable, name);
        thread.setDaemon(true);
        return thread;
    }

    public boolean cancel() { return stop(false); }

    public void writeStdin(String text) throws ChdnHostException {
        Objects.requireNonNull(text);
        if (text.length() > ChdnTaskInput.MAX_WRITE) throw new ChdnHostException("host_input_backpressure",
                "Task input write exceeds 64 KiB", "Split input into smaller chunks", null);
        writeStdin(text.getBytes(java.nio.charset.StandardCharsets.UTF_8));
    }

    public synchronized void writeStdin(byte[] bytes) throws ChdnHostException {
        Objects.requireNonNull(bytes);
        requireInput();
        if (finishing || stopped != null) throw ChdnTaskInput.closed();
        input.write(bytes);
    }

    public synchronized void closeStdin() throws ChdnHostException {
        requireInput();
        input.closeInput();
    }

    public synchronized boolean isStdinOpen() {
        return input != null && !finishing && stopped == null && input.isOpen();
    }

    private void requireInput() throws ChdnHostException {
        if (input == null) throw new ChdnHostException("host_input_disabled", "Task stdin was not enabled",
                "Use ChdnOperations.startInteractive to enable task input", null);
    }

    private boolean stop(boolean timedOut) {
        synchronized (this) {
            if (finishing || stopped != null) return false;
            stopped = new ChdnHostException(timedOut ? "host_operation_timeout" : "host_operation_cancelled",
                    timedOut ? "Operation timed out" : "Operation cancelled",
                    timedOut ? "Increase the timeout or retry the operation" : "Start a new operation to retry", null);
            if (input != null) input.end();
            if (worker != null) worker.interrupt();
            else finishIfQueued();
        }
        return true;
    }

    private void finishIfQueued() {
        // Only successful removal transfers completion from the operation worker.
        if (WORKERS.remove(command)) COMPLETIONS.execute(() -> finishBeforeStart(stopped));
    }

    private void execute() {
        boolean cancelled;
        synchronized (this) {
            if (finishing) return;
            cancelled = stopped != null;
            if (!cancelled) worker = Thread.currentThread();
        }
        if (cancelled) { finish(null, null); return; }
        ChdnResult value = null;
        Exception error = null;
        try {
            value = operations.run(builder, new ChdnListener() {
                public void onEvent(ChdnEvent event) { dispatch(() -> listener.onEvent(event)); }
                public void onStdout(byte[] data) { dispatch(() -> listener.onStdout(data)); }
                public void onStderr(byte[] data) { dispatch(() -> listener.onStderr(data)); }
            }, input);
        } catch (CallbackRejectedException caught) { error = (Exception) caught.getCause(); }
        catch (Exception caught) { error = caught; }
        catch (Error caught) { error = new RuntimeException("Operation failed", caught); }
        finally {
            Thread.interrupted();
            finish(value, error);
        }
    }

    private void dispatch(Runnable callback) { dispatch(callback, false); }

    private void dispatch(Runnable callback, boolean terminal) {
        if (!terminal) {
            synchronized (this) {
                if (stopped != null || Thread.currentThread().isInterrupted()) {
                    throw new RuntimeException("Callback dispatch interrupted", new InterruptedException("Operation stopped"));
                }
            }
        }
        if (callbacks == null) { callback.run(); return; }
        AtomicInteger invocation = new AtomicInteger();
        FutureTask<Void> delivered = new FutureTask<>(() -> {
            synchronized (this) {
                if (!terminal && stopped != null) throw new RuntimeException("Callback dispatch interrupted", new InterruptedException("Operation stopped"));
                if (!invocation.compareAndSet(0, 1)) return;
            }
            callback.run();
        }, null);
        try { callbacks.execute(delivered); }
        catch (RuntimeException rejected) { throw new CallbackRejectedException(rejected); }
        boolean interrupted = false;
        try {
            while (true) {
                try { delivered.get(); break; }
                catch (InterruptedException caught) {
                    interrupted = true;
                    if (invocation.compareAndSet(0, 2)) {
                        delivered.cancel(false);
                        throw new RuntimeException("Callback dispatch interrupted", caught);
                    }
                }
                catch (ExecutionException caught) {
                    Throwable cause = caught.getCause();
                    if (cause instanceof Error) throw (Error) cause;
                    if (cause instanceof RuntimeException) throw (RuntimeException) cause;
                    throw new RuntimeException(cause);
                }
            }
        } finally {
            if (interrupted) Thread.currentThread().interrupt();
        }
    }

    private void finishBeforeStart(Exception error) {
        synchronized (this) {
            finishing = true;
            if (input != null) input.end();
            if (timeout != null) timeout.cancel(false);
            if (stopped != null) {
                if (stopped != error) stopped.addSuppressed(error);
                error = stopped;
            }
            failure = error;
        }
        AtomicInteger invoked = new AtomicInteger();
        Runnable completion = () -> {
            if (!invoked.compareAndSet(0, 1)) return;
            try { listener.onFailure(failure); }
            catch (RuntimeException | Error callbackFailure) {
                if (failure != callbackFailure) failure.addSuppressed(callbackFailure);
            } finally { completed.countDown(); }
        };
        if (callbacks == null) completion.run();
        else {
            try { callbacks.execute(completion); }
            catch (RuntimeException rejected) {
                if (failure != rejected) failure.addSuppressed(rejected);
                completion.run();
            }
        }
    }

    private void finish(ChdnResult value, Exception error) {
        synchronized (this) {
            if (finishing) return;
            finishing = true;
            if (input != null) input.end();
            if (timeout != null) timeout.cancel(false);
            if (stopped != null) {
                if (error != null) stopped.addSuppressed(error);
                error = stopped;
            }
            worker = null;
            result = value;
            failure = error;
        }
        try {
            if (error == null) dispatch(() -> listener.onComplete(value), true);
            else {
                Exception delivered = error;
                dispatch(() -> listener.onFailure(delivered), true);
            }
        } catch (CallbackRejectedException rejected) {
            synchronized (this) {
                if (failure == null) failure = (Exception) rejected.getCause();
                else if (failure != rejected.getCause()) failure.addSuppressed(rejected.getCause());
            }
            try { listener.onFailure(failure); }
            catch (RuntimeException | Error callbackFailure) { if (failure != callbackFailure) failure.addSuppressed(callbackFailure); }
        } catch (RuntimeException | Error callbackFailure) {
            synchronized (this) {
                if (failure == null) failure = new RuntimeException("Completion callback failed", callbackFailure);
                else if (failure != callbackFailure) failure.addSuppressed(callbackFailure);
            }
        } finally {
            completed.countDown();
        }
    }

    private static final class CallbackRejectedException extends RuntimeException {
        CallbackRejectedException(RuntimeException cause) { super(cause); }
    }

    public boolean isDone() { return completed.getCount() == 0; }
    public synchronized boolean isCancelled() { return stopped != null; }

    public ChdnResult await() throws InterruptedException, ExecutionException {
        completed.await();
        return outcome();
    }

    public ChdnResult await(long timeout, TimeUnit unit) throws InterruptedException, ExecutionException, TimeoutException {
        if (!completed.await(timeout, Objects.requireNonNull(unit))) throw new TimeoutException("Operation is still running");
        return outcome();
    }

    private synchronized ChdnResult outcome() throws ExecutionException {
        if (failure != null) throw new ExecutionException(failure);
        return result;
    }
}
