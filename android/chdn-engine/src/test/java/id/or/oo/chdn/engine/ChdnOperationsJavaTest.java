package id.or.oo.chdn.engine;

import org.junit.Test;
import org.junit.Before;
import org.junit.After;
import java.io.File;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.io.ByteArrayOutputStream;
import static org.junit.Assert.*;

public class ChdnOperationsJavaTest {
    private File directory;
    private ChdnOperations operations;
    @Before public void setup() throws Exception {
        directory = Files.createTempDirectory("chdn-java-test").toFile();
        ChdnHost host = new ChdnHost() {
            public File getNativeLibDir() { return directory; }
            public File getPrefixDir() { return directory; }
            public File getHomeDir() { return directory; }
            public File getCacheDir() { return directory; }
            public String getPackageName() { return "test.chdn"; }
        };
        ChdnRuntime runtime = new ChdnRuntime(host);
        assertTrue(runtime.loginArguments(directory).contains("root"));
        operations = new ChdnOperations(runtime);
    }
    @After public void cleanup() throws Exception {
        try (java.util.stream.Stream<java.nio.file.Path> paths = Files.walk(directory.toPath())) {
            paths.sorted(java.util.Comparator.reverseOrder()).forEach(path -> path.toFile().delete());
        }
    }
    private String record(int sequence, String type, String fields) {
        return "printf '%s\\n' '{\"version\":1,\"operation_id\":\"'\"$PDN_OPERATION_ID\"'\",\"sequence\":" + sequence + ",\"operation\":\"exec\",\"type\":\"" + type + "\"" + fields + "}' >> \"$PDN_EVENT_FILE\"; ";
    }
    private String started() { return record(1, "started", ""); }
    private String result(int status, String outcome) {
        return record(2, "result", ",\"exit_code\":" + status + ",\"outcome\":\"" + outcome + "\"");
    }
    private ProcessBuilder shell(String script) { return new ProcessBuilder("/bin/sh", "-c", script); }
    @Test public void eventChannelSurvivesSuClearingInheritedEnvironment() throws Exception {
        TestHost host = new TestHost(directory);
        TestHost.script(host.getSuBinary(), "exec env -i PATH=\"$PATH\" sh -c \"$2\"");
        ChdnRuntime runtime = new ChdnRuntime(host);
        String uid = Long.toString(((Number) Files.getAttribute(directory.toPath(), "unix:uid")).longValue());
        TestHost.script(runtime.getExecutable(),
            "test \"$CHDN_EVENT_OWNER_UID\" = " + uid + " || exit 7; " + started() + result(0, "success"));
        List<String> types = new ArrayList<>();
        ChdnResult result = new ChdnOperations(runtime).run(runtime.exec("demo", List.of("true")), new ChdnListener() {
            public void onEvent(ChdnEvent event) { types.add(event.getType()); }
        });
        assertTrue(result.isSuccess());
        assertEquals(List.of("started", "result"), types);
        assertEquals(0, host.getCacheDir().list().length);
    }

    @Test public void javaCallbacksPreserveBytesAndCallerThread() throws Exception {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        ByteArrayOutputStream err = new ByteArrayOutputStream();
        List<ChdnEvent> events = new ArrayList<>();
        Thread caller = Thread.currentThread();
        int[] complete = {0};
        ProcessBuilder builder = shell(started() + "printf '\\000\\377x'; printf 'error' >&2; " + result(0, "success"));
        ChdnResult result = operations.run(builder, new ChdnListener() {
            public void onEvent(ChdnEvent event) { assertSame(caller, Thread.currentThread()); events.add(event); }
            public void onStdout(byte[] data) { out.write(data, 0, data.length); }
            public void onStderr(byte[] data) { err.write(data, 0, data.length); }
            public void onComplete(ChdnResult value) { complete[0]++; }
        });
        assertTrue(result.isSuccess());
        assertEquals(0, result.getExitCode());
        assertArrayEquals(new byte[]{0, (byte)255, 'x'}, out.toByteArray());
        assertEquals("error", err.toString("UTF-8"));
        assertEquals(2, events.size());
        assertEquals(1, complete[0]);
        assertFalse(builder.environment().containsKey("PDN_EVENT_FILE"));
        assertEquals(0, directory.list().length);
    }
    @Test public void actualFailuresAndMissingEventsRemainVisible() throws Exception {
        ChdnResult guest = operations.run(shell(started() + result(7, "guest_exit") + "exit 7"), new ChdnListener() {});
        assertEquals("guest_exit", guest.getOutcome());
        assertEquals(7, guest.getExitCode());
        assertFalse(guest.isSuccess());
        ChdnResult manager = operations.run(shell(started() + result(1, "manager_error") + "exit 1"), new ChdnListener() {});
        assertEquals("manager_error", manager.getOutcome());
        ChdnResult missing = operations.run(shell("exit 9"), new ChdnListener() {});
        assertEquals("host_protocol_error", missing.getOutcome());
        assertEquals(9, missing.getExitCode());
        assertEquals("event_protocol", missing.getCode());
    }
    @Test public void malformedTruncatedAndInconsistentEventsAreRejected() throws Exception {
        String[] invalid = {
            "printf 'bad\\n' > \"$PDN_EVENT_FILE\"",
            started() + "printf '{}' >> \"$PDN_EVENT_FILE\"",
            started() + result(1, "success"),
            started() + result(2, "guest_exit"),
            "PDN_OPERATION_ID=wrong; " + started() + result(0, "success"),
            started() + record(1, "result", ",\"exit_code\":0,\"outcome\":\"success\""),
            started() + result(0, "success") + record(3, "stage", ",\"stage\":\"late\"")
        };
        for (String script : invalid) {
            ChdnResult result = operations.run(shell(script), new ChdnListener() {});
            assertEquals(script, "host_protocol_error", result.getOutcome());
            assertEquals(0, result.getExitCode());
        }
    }
    @Test public void bothLargeStreamsDrainThroughBoundedQueue() throws Exception {
        long[] counts = {0, 0};
        ChdnResult result = operations.run(shell(started() + "head -c 1048576 /dev/zero & head -c 1048576 /dev/zero >&2 & wait; " + result(0, "success")), new ChdnListener() {
            public void onStdout(byte[] data) { counts[0] += data.length; }
            public void onStderr(byte[] data) { counts[1] += data.length; }
        });
        assertTrue(result.isSuccess());
        assertEquals(1048576, counts[0]);
        assertEquals(1048576, counts[1]);
    }
    @Test public void diagnosticThenSuccessfulFallbackIsValid() throws Exception {
        List<ChdnEvent> events = new ArrayList<>();
        String script = started() + record(2, "error", ",\"code\":\"DOWNLOAD\",\"message\":\"retry\",\"suggestion\":\"mirror\"")
            + record(3, "progress", ",\"stage\":\"download\",\"current\":5,\"total\":10,\"percent\":50")
            + record(4, "result", ",\"exit_code\":0,\"outcome\":\"success\"");
        assertTrue(operations.run(shell(script), new ChdnListener() {
            public void onEvent(ChdnEvent event) { events.add(event); }
        }).isSuccess());
        assertEquals("DOWNLOAD", events.get(1).getCode());
        assertEquals("retry", events.get(1).getMessage());
        assertEquals("mirror", events.get(1).getSuggestion());
        assertEquals(Integer.valueOf(50), events.get(2).getPercent());
        assertEquals("download", events.get(2).getStage());
        assertEquals(Long.valueOf(5), events.get(2).getCurrent());
        assertEquals(Long.valueOf(10), events.get(2).getTotal());
        assertEquals(1, events.get(0).getVersion());
        assertEquals("exec", events.get(0).getOperation());
        assertEquals("started", events.get(0).getType());
        assertEquals(1, events.get(0).getSequence());
        assertNotNull(events.get(0).getOperationId());
        assertNull(events.get(0).getCurrent());
        assertNull(events.get(0).getTotal());
        assertNull(events.get(0).getPercent());
    }
    @Test public void callbackFailureCleansUpAndPropagates() throws Exception {
        RuntimeException failure = new RuntimeException("listener failed");
        long start = System.nanoTime();
        try {
            operations.run(shell(started() + "while :; do printf x; done"), new ChdnListener() {
                public void onStdout(byte[] data) { throw failure; }
            });
            fail();
        } catch (RuntimeException actual) { assertSame(failure, actual); }
        assertTrue((System.nanoTime() - start) / 1000000 < 5000);
        assertEquals(0, directory.list().length);
    }
    @Test public void interruptionRestoresFlagAndDeletesFile() throws Exception {
        Thread.currentThread().interrupt();
        try {
            operations.run(shell("while :; do printf x; done"), new ChdnListener() {});
            fail();
        } catch (InterruptedException expected) {
            assertTrue(Thread.currentThread().isInterrupted());
        } finally { Thread.interrupted(); }
        assertEquals(0, directory.list().length);
    }
    @Test public void eventAndCompletionCallbackFailuresPropagate() throws Exception {
        RuntimeException failure = new RuntimeException("callback");
        for (boolean onComplete : new boolean[]{false, true}) {
            try {
                operations.run(shell(started() + result(0, "success")), new ChdnListener() {
                    public void onEvent(ChdnEvent event) { if (!onComplete) throw failure; }
                    public void onComplete(ChdnResult result) { if (onComplete) throw failure; }
                });
                fail();
            } catch (RuntimeException actual) { assertSame(failure, actual); }
            assertEquals(0, directory.list().length);
        }
    }
    @Test public void guestMetadataAndHostErrorGettersAreJavaUsable() throws Exception {
        String script = started() + record(2, "result", ",\"exit_code\":143,\"outcome\":\"guest_exit\",\"guest_signal\":15,\"code\":\"guest_signal\",\"message\":\"signal\",\"suggestion\":\"retry\"") + "exit 143";
        ChdnResult result = operations.run(shell(script), new ChdnListener() {});
        assertEquals(Integer.valueOf(15), result.getGuestSignal());
        assertNull(result.getGuestExitCode());
        assertEquals("guest_signal", result.getCode());
        assertEquals("signal", result.getMessage());
        assertEquals("retry", result.getSuggestion());
        assertNotNull(result.getOperationId());
        ChdnResult missing = operations.run(shell("exit 0"), new ChdnListener() {});
        assertFalse(missing.isSuccess());
        assertNotNull(missing.getMessage());
        assertNotNull(missing.getSuggestion());
        assertNull(missing.getGuestSignal());
    }
    @Test public void oversizedAndInvalidUtf8RecordsAreRejected() throws Exception {
        for (String script : new String[]{"head -c 17000 /dev/zero > \"$PDN_EVENT_FILE\"", "printf '\\377\\n' > \"$PDN_EVENT_FILE\""}) {
            assertEquals("host_protocol_error", operations.run(shell(script), new ChdnListener() {}).getOutcome());
        }
    }
    @Test public void startFailureDeletesPrivateFile() throws Exception {
        try { operations.run(new ProcessBuilder("/nonexistent/chdn-test"), new ChdnListener() {}); fail(); }
        catch (java.io.IOException expected) { }
        assertEquals(0, directory.list().length);
    }
    @Test public void invalidSchemaFieldsAndGuestMetadataAreRejected() throws Exception {
        String[] fields = {
            ",\"outcome\":\"unknown\",\"exit_code\":0",
            ",\"outcome\":\"success\",\"exit_code\":256",
            ",\"outcome\":\"success\",\"exit_code\":0,\"guest_exit_code\":1",
            ",\"outcome\":\"success\",\"exit_code\":0,\"guest_signal\":0",
            ",\"outcome\":\"success\",\"exit_code\":0,\"guest_exit_code\":0,\"guest_signal\":15",
            ",\"outcome\":\"success\",\"exit_code\":0,\"percent\":101",
            ",\"outcome\":\"success\",\"exit_code\":0,\"total\":-2",
            ",\"outcome\":\"success\",\"exit_code\":0,\"message\":4",
            ",\"outcome\":\"success\",\"exit_code\":0.0"
        };
        for (String field : fields) {
            assertEquals("host_protocol_error", operations.run(shell(started() + record(2, "result", field)), new ChdnListener() {}).getOutcome());
        }
        for (String script : new String[]{record(1, "unknown", ""), record(1, "stage", ""), started() + record(2, "started", "")}) {
            assertEquals("host_protocol_error", operations.run(shell(script), new ChdnListener() {}).getOutcome());
        }
    }
    @Test public void boundedChannelRejectsOversizedTotalFile() throws Exception {
        assertEquals("host_protocol_error", operations.run(shell("head -c 8388609 /dev/zero > \"$PDN_EVENT_FILE\""), new ChdnListener() {}).getOutcome());
    }
    @Test public void partialUtf8LinesAreDeliveredWhenCompleted() throws Exception {
        List<ChdnEvent> events = new ArrayList<>();
        String script = started() + "{ printf '%s' '{\"version\":1,\"operation_id\":\"'\"$PDN_OPERATION_ID\"'\",\"sequence\":2,\"operation\":\"exec\",\"type\":\"stage\",\"stage\":\"'; printf '\\344'; sleep 0.03; printf '\\270\\255'; printf '%s\\n' '\"}'; } >> \"$PDN_EVENT_FILE\"; "
            + record(3, "result", ",\"exit_code\":0,\"outcome\":\"success\",\"guest_exit_code\":0");
        ChdnResult result = operations.run(shell(script), new ChdnListener() {
            public void onEvent(ChdnEvent event) { events.add(event); }
        });
        assertTrue(result.isSuccess());
        assertEquals("中", events.get(1).getStage());
        assertEquals(Integer.valueOf(0), result.getGuestExitCode());
        assertEquals(Integer.valueOf(0), events.get(2).getGuestExitCode());
    }
    @Test public void callerEnvironmentAndDirectoryArePreserved() throws Exception {
        ByteArrayOutputStream output = new ByteArrayOutputStream();
        ProcessBuilder builder = shell(started() + "printf '%s' \"$PDN_TEST_VALUE\"; [ \"$PWD\" = \"$PDN_TEST_DIRECTORY\" ] || exit 12; [ \"$(stat -c %a \"$PDN_EVENT_FILE\")\" = 600 ] || exit 13; " + result(0, "success"));
        builder.directory(directory);
        builder.environment().put("PDN_TEST_VALUE", "caller value");
        builder.environment().put("PDN_TEST_DIRECTORY", directory.getAbsolutePath());
        builder.environment().put("PDN_OPERATION_ID", "caller-operation");
        assertTrue(operations.run(builder, new ChdnListener() {
            public void onStdout(byte[] bytes) { output.write(bytes, 0, bytes.length); }
        }).isSuccess());
        assertEquals("caller value", output.toString("UTF-8"));
        assertEquals("caller-operation", builder.environment().get("PDN_OPERATION_ID"));
        assertEquals(directory, builder.directory());
    }
    @Test public void primaryGuestStatusCanDifferFromProcessStatus() throws Exception {
        ChdnResult result = operations.run(shell(started() + record(2, "result", ",\"exit_code\":37,\"outcome\":\"guest_exit\",\"guest_exit_code\":0") + "exit 37"), new ChdnListener() {});
        assertEquals("guest_exit", result.getOutcome());
        assertEquals(37, result.getExitCode());
        assertEquals(Integer.valueOf(0), result.getGuestExitCode());
        assertFalse(result.isSuccess());
    }
    @Test public void inheritedDescriptorsDoNotBlockReturnOrCallbackCleanup() throws Exception {
        long start = System.nanoTime();
        assertTrue(operations.run(shell(started() + result(0, "success") + "sleep 2 & exit 0"), new ChdnListener() {}).isSuccess());
        assertTrue((System.nanoTime() - start) / 1000000 < 1500);
        RuntimeException failure = new RuntimeException("callback");
        start = System.nanoTime();
        try {
            operations.run(shell(started() + "sleep 2 & while :; do printf x; done"), new ChdnListener() {
                public void onStdout(byte[] data) { throw failure; }
            });
            fail();
        } catch (RuntimeException actual) { assertSame(failure, actual); }
        assertTrue((System.nanoTime() - start) / 1000000 < 1500);
    }
    @Test public void requiredFieldsAndCancellationSignalAreValidated() throws Exception {
        for (String record : new String[]{record(2, "stage", ""), record(2, "progress", ",\"current\":-1,\"total\":-1"), record(2, "progress", ",\"current\":0,\"total\":-1,\"percent\":0"), record(2, "error", ",\"code\":\"error\"")}) {
            assertEquals("host_protocol_error", operations.run(shell(started() + record), new ChdnListener() {}).getOutcome());
        }
        ChdnResult cancelled = operations.run(shell(started() + record(2, "result", ",\"outcome\":\"cancelled\",\"exit_code\":130,\"signal\":2") + "exit 130"), new ChdnListener() {});
        assertEquals("cancelled", cancelled.getOutcome());
        assertEquals(Integer.valueOf(2), cancelled.getSignal());
    }
    @Test public void trailingDataAfterJsonIsRejected() throws Exception {
        String script = started() + "printf '%s\\n' '{\"version\":1,\"operation_id\":\"'\"$PDN_OPERATION_ID\"'\",\"sequence\":2,\"operation\":\"exec\",\"type\":\"result\",\"outcome\":\"success\",\"exit_code\":0} trailing' >> \"$PDN_EVENT_FILE\"";
        assertEquals("host_protocol_error", operations.run(shell(script), new ChdnListener() {}).getOutcome());
    }
    @Test public void mergedOrRedirectedStreamsAreRejected() throws Exception {
        try { operations.run(shell("exit 0").redirectErrorStream(true), new ChdnListener() {}); fail(); }
        catch (IllegalArgumentException expected) { }
        try { operations.run(shell("exit 0").redirectOutput(new File(directory, "log")), new ChdnListener() {}); fail(); }
        catch (IllegalArgumentException expected) { }
    }
    @Test public void commandDenialEventsAreTypedAndMalformedNamesAreRejected() throws Exception {
        String refusal = record(2, "execution_denied", ",\"code\":\"policy_exec_denied\",\"program\":\"/bin/busybox\",\"cwd\":\"/workspace\",\"reason\":\"command_denied\",\"command\":\"rm\",\"rule_index\":1,\"errno\":13,\"message\":\"refused\",\"suggestion\":\"ask host\"");
        List<ChdnEvent> records = new ArrayList<>();
        ChdnResult result = operations.run(shell(started() + refusal + record(3, "result", ",\"exit_code\":0,\"outcome\":\"success\",\"denied_executions\":1")), new ChdnListener() {
            public void onEvent(ChdnEvent event) { records.add(event); }
        });
        assertTrue(result.isSuccess());
        assertEquals("/bin/busybox", records.get(1).getProgram());
        assertEquals("/workspace", records.get(1).getWorkingDirectory());
        assertEquals("command_denied", records.get(1).getReason());
        assertEquals(Integer.valueOf(13), records.get(1).getErrno());
        assertEquals(Integer.valueOf(1), records.get(1).getRuleIndex());
        assertEquals("rm", records.get(1).getCommandName());
        assertEquals(Integer.valueOf(1), result.getDeniedExecutions());
        assertEquals("host_protocol_error", operations.run(shell(started() + refusal.replace("rm", "/bin/rm")), new ChdnListener() {}).getOutcome());
    }
}
