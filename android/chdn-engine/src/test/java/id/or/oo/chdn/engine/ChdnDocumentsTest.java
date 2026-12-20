package id.or.oo.chdn.engine;

import java.io.*;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.atomic.AtomicInteger;
import org.json.JSONObject;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;
import static org.junit.Assert.*;

public class ChdnDocumentsTest {
    @Rule public TemporaryFolder temporary = new TemporaryFolder();
    private ChdnRuntime runtime() throws Exception {
        File base = temporary.newFolder();
        return new ChdnRuntime(new TestHost(base));
    }
    private ChdnResult result(boolean success) throws Exception {
        return new ChdnResult("test", success ? 0 : 2, new ChdnEvent(new JSONObject()
                .put("outcome", success ? "success" : "manager_error").put("code", "archive_invalid")));
    }
    private void clean(ChdnRuntime runtime) {
        File[] entries = new File(runtime.environment().get("TMPDIR")).listFiles();
        assertNotNull(entries);
        assertEquals(0, entries.length);
    }
    @Test public void importRoutesPreserveDataAndCleanBeforeCompletion() throws Exception {
        ChdnRuntime runtime = runtime();
        AtomicInteger calls = new AtomicInteger();
        ChdnResult success = result(true);
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> {
            java.util.List<String> args = TestHost.argv(builder);
            java.util.List<String> expected = java.util.List.of(
                java.util.List.of("install", "alpine", "--archive"),
                java.util.List.of("install", "alpine", "--name", "work", "--archive"),
                java.util.List.of("restore", "restored"),
                java.util.List.of("restore", "imported")
            ).get(calls.get());
            int index = 1 + expected.size();
            assertEquals(expected, args.subList(1, index));
            String path = args.get(index);
            assertEquals(calls.get() == 3 ? java.util.List.of("--from-pdn") : java.util.List.of(),
                    args.subList(index + 1, args.size()));
            assertArrayEquals(new byte[]{1, 2, 3}, Files.readAllBytes(new File(path).toPath()));
            calls.incrementAndGet();
            listener.onStdout(new byte[]{4});
            listener.onComplete(success);
            return success;
        });
        AtomicInteger completions = new AtomicInteger();
        AtomicInteger output = new AtomicInteger();
        ChdnListener listener = new ChdnListener() {
            public void onComplete(ChdnResult result) { clean(runtime); completions.incrementAndGet(); }
            public void onStdout(byte[] bytes) { output.incrementAndGet(); }
        };
        assertTrue(documents.install("alpine", new ByteArrayInputStream(new byte[]{1, 2, 3}), listener).isSuccess());
        assertTrue(documents.installAs("alpine", "work", new ByteArrayInputStream(new byte[]{1, 2, 3}), listener).isSuccess());
        assertTrue(documents.restore("restored", new ByteArrayInputStream(new byte[]{1, 2, 3}), listener).isSuccess());
        assertTrue(documents.migrateFromPdn("imported", new ByteArrayInputStream(new byte[]{1, 2, 3}), listener).isSuccess());
        assertEquals(4, calls.get()); assertEquals(4, completions.get()); assertEquals(4, output.get());
    }
    @Test public void customImportsStageBytesAndForwardOptionalChecksum() throws Exception {
        ChdnRuntime runtime = runtime();
        ChdnResult success = result(true);
        String digest = "ab".repeat(32);
        AtomicInteger calls = new AtomicInteger();
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> {
            java.util.List<String> args = TestHost.argv(builder);
            assertEquals(java.util.Arrays.asList("install", "custom", "--as", "work", "--archive"), args.subList(1, 6));
            assertArrayEquals(new byte[]{1, 2}, Files.readAllBytes(new File(args.get(6)).toPath()));
            if (calls.getAndIncrement() == 0) assertEquals(7, args.size());
            else assertEquals(java.util.Arrays.asList("--sha256", digest), args.subList(7, args.size()));
            return success;
        });
        ChdnListener listener = new ChdnListener() {
            public void onComplete(ChdnResult result) { clean(runtime); }
        };
        ByteArrayInputStream input = new ByteArrayInputStream(new byte[]{1, 2}) {
            public void close() { fail("Caller owns input"); }
        };
        assertThrows(IllegalArgumentException.class, () -> documents.installCustom("work", input, "bad", listener));
        clean(runtime);
        assertSame(success, documents.installCustom("work", input, listener));
        input.reset();
        assertSame(success, documents.installCustom("work", input, digest, listener));
        assertEquals(2, calls.get());
    }
    @Test public void ociImportStagesArchiveAndCleansBeforeCompletion() throws Exception {
        ChdnRuntime runtime = runtime();
        ChdnResult success = result(true);
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> {
            java.util.List<String> args = TestHost.argv(builder);
            assertEquals(7, args.size());
            assertEquals(java.util.Arrays.asList("install", "oci", "--as", "work", "--archive"), args.subList(1, 6));
            assertArrayEquals(new byte[]{1, 2}, Files.readAllBytes(new File(args.get(6)).toPath()));
            return success;
        });
        AtomicInteger completions = new AtomicInteger();
        ChdnListener listener = new ChdnListener() {
            public void onComplete(ChdnResult result) { clean(runtime); completions.incrementAndGet(); }
        };
        ByteArrayInputStream input = new ByteArrayInputStream(new byte[]{1, 2}) {
            public void close() { fail("Caller owns input"); }
        };
        assertThrows(IllegalArgumentException.class, () -> documents.installOci("../work", input, listener));
        clean(runtime);
        assertSame(success, documents.installOci("work", input, listener));
        assertEquals(1, completions.get());
    }
    @Test public void exportWritesCompletedBackupAndKeepsCallerStreamOpen() throws Exception {
        ChdnRuntime runtime = runtime();
        ChdnResult success = result(true);
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> {
            assertEquals(java.util.List.of("backup", "alpine", "-"), TestHost.argv(builder).subList(1, 4));
            listener.onStdout(new byte[]{5});
            listener.onStdout(new byte[]{6});
            return success;
        });
        boolean[] closed = {false};
        ByteArrayOutputStream output = new ByteArrayOutputStream() {
            public void close() { closed[0] = true; }
        };
        assertTrue(documents.backup("alpine", output, new ChdnListener() {}).isSuccess());
        assertArrayEquals(new byte[]{5, 6}, output.toByteArray());
        assertFalse(closed[0]); clean(runtime);
    }
    @Test public void failedNativeBackupLeavesDestinationUntouched() throws Exception {
        ChdnRuntime runtime = runtime(); ChdnResult failure = result(false);
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> failure);
        ByteArrayOutputStream output = new ByteArrayOutputStream(); output.write(9);
        assertFalse(documents.backup("missing", output, new ChdnListener() {}).isSuccess());
        assertArrayEquals(new byte[]{9}, output.toByteArray()); clean(runtime);
    }
    @Test public void killedBackupCleansPartialArchiveWithoutFollowingLinks() throws Exception {
        ChdnRuntime runtime = runtime();
        ChdnResult failure = result(false);
        Path outside = temporary.newFolder().toPath();
        Path keep = Files.write(outside.resolve("keep"), new byte[]{7});
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> {
            listener.onStdout(new byte[]{1});
            Path directory = new File(runtime.environment().get("TMPDIR")).listFiles()[0].toPath();
            Files.write(directory.resolve(".pdn-backup-ABC123"), new byte[]{1});
            Files.createSymbolicLink(directory.resolve("link"), outside);
            return failure;
        });
        assertSame(failure, documents.backup("alpine", new ByteArrayOutputStream(), new ChdnListener() {}));
        clean(runtime);
        assertArrayEquals(new byte[]{7}, Files.readAllBytes(keep));
    }
    @Test public void importIoFailureIsStructuredAndDoesNotLaunchNative() throws Exception {
        ChdnRuntime runtime = runtime();
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> { fail(); return null; });
        InputStream input = new InputStream() { public int read() throws IOException { throw new IOException("offline provider"); } };
        try { documents.install("alpine", input, new ChdnListener() {}); fail(); }
        catch (ChdnHostException failure) { assertEquals("host_document_io_failed", failure.getCode()); }
        clean(runtime);
    }
    @Test public void exportFailureHasNoSuccessfulCompletionAndCleans() throws Exception {
        ChdnRuntime runtime = runtime(); ChdnResult success = result(true);
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> {
            listener.onStdout(new byte[]{1}); return success;
        });
        OutputStream output = new OutputStream() { public void write(int value) throws IOException { throw new IOException("full"); } };
        try { documents.backup("alpine", output, new ChdnListener() { public void onComplete(ChdnResult result) { fail(); } }); fail(); }
        catch (ChdnHostException failure) { assertEquals("host_document_io_failed", failure.getCode()); }
        clean(runtime);
    }
    @Test public void interruptedTransferStopsBeforeNativeAndCleans() throws Exception {
        ChdnRuntime runtime = runtime();
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> { fail(); return null; });
        Thread.currentThread().interrupt();
        try { documents.restore("restored", new ByteArrayInputStream(new byte[]{1}), new ChdnListener() {}); fail(); }
        catch (InterruptedException expected) { assertTrue(Thread.currentThread().isInterrupted()); }
        finally { Thread.interrupted(); }
        clean(runtime);
    }
    @Test public void invalidArgumentsDoNotConsumeInputAndClean() throws Exception {
        ChdnRuntime runtime = runtime();
        ChdnDocuments documents = new ChdnDocuments(runtime, (builder, listener) -> { fail(); return null; });
        InputStream input = new InputStream() { public int read() { fail(); return -1; } };
        try { documents.restore("../bad", input, new ChdnListener() {}); fail(); }
        catch (IllegalArgumentException expected) {}
        clean(runtime);
    }
}
