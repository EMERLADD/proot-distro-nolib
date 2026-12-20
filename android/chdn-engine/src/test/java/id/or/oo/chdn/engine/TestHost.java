package id.or.oo.chdn.engine;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.List;
import static org.junit.Assert.*;

final class TestHost implements ChdnHost {
    private final File base;

    TestHost(File base) throws IOException {
        this.base = base;
        script(getSuBinary(), "test \"$1\" = -c || exit 64\nexec sh -c \"$2\"");
        script(new File(base, "libchdn.so"), "printf '%s\\n' \"$0\" \"$@\"");
    }

    // Runtime supplies Android's PATH. Expose the host shell and env on Linux CI.
    static void script(File file, String body) throws IOException {
        String shell = new File("/system/bin/sh").isFile() ? "/system/bin/sh" : "/bin/sh";
        Files.write(file.toPath(), ("#!" + shell + "\nexport PATH=/system/bin:/usr/bin:/bin\n" + body + "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
        assertTrue(file.setExecutable(true));
    }

    public File getNativeLibDir() { return base; }
    public File getPrefixDir() { return base; }
    public File getHomeDir() { return base; }
    public File getCacheDir() { return new File(base, "cache"); }
    public File getSuBinary() { return new File(base, "fake su"); }
    public String getPackageName() { return "test.chdn"; }

    static List<String> argv(ProcessBuilder builder) throws IOException {
        Process process = builder.start();
        try {
            String output = new String(process.getInputStream().readAllBytes(), java.nio.charset.StandardCharsets.UTF_8);
            assertEquals(0, process.waitFor());
            return Arrays.asList(output.split("\n"));
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new IOException(e);
        }
    }
}
