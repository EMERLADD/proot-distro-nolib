package id.or.oo.chdn.engine;

import android.content.ContentResolver;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.UncheckedIOException;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.attribute.BasicFileAttributes;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.Objects;

public final class ChdnDocuments {
    interface Runner { ChdnResult run(ProcessBuilder builder, ChdnListener listener) throws IOException, InterruptedException; }
    private final ChdnRuntime runtime;
    private final Runner runner;
    public ChdnDocuments(ChdnRuntime runtime) { this(runtime, new ChdnOperations(runtime)::run); }
    ChdnDocuments(ChdnRuntime runtime, Runner runner) {
        this.runtime = Objects.requireNonNull(runtime);
        this.runner = Objects.requireNonNull(runner);
    }

    public ChdnResult install(String distro, InputStream input, ChdnListener listener) throws IOException, InterruptedException {
        return importing(input, file -> runtime.install(distro, null, file), listener);
    }
    public ChdnResult installAs(String distro, String name, InputStream input, ChdnListener listener) throws IOException, InterruptedException {
        return importing(input, file -> runtime.installAs(distro, name, null, file), listener);
    }
    public ChdnResult installCustom(String alias, InputStream input, ChdnListener listener) throws IOException, InterruptedException {
        return installCustom(alias, input, null, listener);
    }
    public ChdnResult installCustom(String alias, InputStream input, String sha256, ChdnListener listener) throws IOException, InterruptedException {
        return importing(input, file -> runtime.installCustomArchive(alias, file, sha256), listener);
    }
    public ChdnResult installOci(String alias, InputStream input, ChdnListener listener) throws IOException, InterruptedException {
        return importing(input, file -> runtime.installOciArchive(alias, file), listener);
    }
    public ChdnResult restore(String name, InputStream input, ChdnListener listener) throws IOException, InterruptedException {
        return importing(input, file -> runtime.restore(name, file), listener);
    }
    public ChdnResult migrateFromPdn(String name, InputStream input, ChdnListener listener) throws IOException, InterruptedException {
        return importing(input, file -> runtime.migrateFromPdnArchive(name, file), listener);
    }
    public ChdnResult backup(String name, OutputStream output, ChdnListener listener) throws IOException, InterruptedException {
        Objects.requireNonNull(output);
        return exporting(name, () -> output, false, listener);
    }
    private interface Output { OutputStream open() throws IOException; }
    private ChdnResult exporting(String name, Output destination, boolean owned, ChdnListener listener) throws IOException, InterruptedException {
        Objects.requireNonNull(listener);
        ChdnResult result;
        try (Staging staging = staging()) {
            // A file created by root with mode 0600 is unreadable to the app.
            // Capture the archive in an app-owned file before opening the destination.
            ProcessBuilder command = runtime.backupToStdout(name);
            try (OutputStream archive = Files.newOutputStream(staging.archive)) {
                result = runner.run(command, new ChdnListener() {
                    public void onEvent(ChdnEvent event) { listener.onEvent(event); }
                    public void onStderr(byte[] data) { listener.onStderr(data); }
                    public void onStdout(byte[] data) {
                        try { archive.write(data); }
                        catch (IOException failure) { throw new UncheckedIOException(failure); }
                    }
                });
            } catch (UncheckedIOException failure) { throw documentFailure(failure.getCause()); }
            if (result.isSuccess()) {
                try (InputStream input = Files.newInputStream(staging.archive)) {
                    OutputStream output = destination.open();
                    if (owned) {
                        try (OutputStream closeable = output) { copy(input, closeable); closeable.flush(); }
                    } else { copy(input, output); output.flush(); }
                } catch (IOException | SecurityException failure) { throw documentFailure(failure); }
            }
        }
        listener.onComplete(result);
        return result;
    }

    public ChdnResult install(String distro, ContentResolver resolver, Uri uri, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = input(resolver, uri)) { return install(distro, input, listener); }
    }
    public ChdnResult installAs(String distro, String name, ContentResolver resolver, Uri uri, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = input(resolver, uri)) { return installAs(distro, name, input, listener); }
    }
    public ChdnResult installCustom(String alias, ContentResolver resolver, Uri uri, ChdnListener listener) throws IOException, InterruptedException {
        return installCustom(alias, resolver, uri, null, listener);
    }
    public ChdnResult installCustom(String alias, ContentResolver resolver, Uri uri, String sha256, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = input(resolver, uri)) { return installCustom(alias, input, sha256, listener); }
    }
    public ChdnResult installOci(String alias, ContentResolver resolver, Uri uri, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = input(resolver, uri)) { return installOci(alias, input, listener); }
    }
    public ChdnResult restore(String name, ContentResolver resolver, Uri uri, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = input(resolver, uri)) { return restore(name, input, listener); }
    }
    public ChdnResult migrateFromPdn(String name, ContentResolver resolver, Uri uri, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = input(resolver, uri)) { return migrateFromPdn(name, input, listener); }
    }
    public ChdnResult backup(String name, ContentResolver resolver, Uri uri, ChdnListener listener) throws IOException, InterruptedException {
        Objects.requireNonNull(resolver);
        Objects.requireNonNull(uri);
        return exporting(name, () -> output(resolver, uri), true, listener);
    }
    public ChdnResult install(String distro, ParcelFileDescriptor descriptor, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = descriptorInput(descriptor)) { return install(distro, input, listener); }
    }
    public ChdnResult installAs(String distro, String name, ParcelFileDescriptor descriptor, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = descriptorInput(descriptor)) { return installAs(distro, name, input, listener); }
    }
    public ChdnResult installCustom(String alias, ParcelFileDescriptor descriptor, ChdnListener listener) throws IOException, InterruptedException {
        return installCustom(alias, descriptor, null, listener);
    }
    public ChdnResult installCustom(String alias, ParcelFileDescriptor descriptor, String sha256, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = descriptorInput(descriptor)) { return installCustom(alias, input, sha256, listener); }
    }
    public ChdnResult installOci(String alias, ParcelFileDescriptor descriptor, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = descriptorInput(descriptor)) { return installOci(alias, input, listener); }
    }
    public ChdnResult restore(String name, ParcelFileDescriptor descriptor, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = descriptorInput(descriptor)) { return restore(name, input, listener); }
    }
    public ChdnResult migrateFromPdn(String name, ParcelFileDescriptor descriptor, ChdnListener listener) throws IOException, InterruptedException {
        try (InputStream input = descriptorInput(descriptor)) { return migrateFromPdn(name, input, listener); }
    }
    public ChdnResult backup(String name, ParcelFileDescriptor descriptor, ChdnListener listener) throws IOException, InterruptedException {
        Objects.requireNonNull(descriptor);
        return exporting(name, () -> descriptorOutput(descriptor), true, listener);
    }

    private interface Builder { ProcessBuilder create(File file); }
    private ChdnResult importing(InputStream input, Builder builder, ChdnListener listener) throws IOException, InterruptedException {
        Objects.requireNonNull(input);
        Objects.requireNonNull(listener);
        ChdnResult result;
        try (Staging staging = staging()) {
            ProcessBuilder command = builder.create(staging.archive.toFile());
            try (OutputStream output = Files.newOutputStream(staging.archive)) { copy(input, output); }
            catch (IOException | SecurityException failure) { throw documentFailure(failure); }
            result = runner.run(command, forwarding(listener));
        }
        listener.onComplete(result);
        return result;
    }
    private static ChdnListener forwarding(ChdnListener listener) {
        return new ChdnListener() {
            public void onEvent(ChdnEvent event) { listener.onEvent(event); }
            public void onStdout(byte[] data) { listener.onStdout(data); }
            public void onStderr(byte[] data) { listener.onStderr(data); }
        };
    }
    private static void copy(InputStream input, OutputStream output) throws IOException, InterruptedException {
        byte[] buffer = new byte[65536];
        while (true) {
            if (Thread.currentThread().isInterrupted()) throw new InterruptedException("Document transfer interrupted");
            int size = input.read(buffer);
            if (size < 0) break;
            if (size == 0) {
                int value = input.read();
                if (value < 0) break;
                output.write(value);
            } else output.write(buffer, 0, size);
        }
    }
    private Staging staging() throws ChdnHostException {
        try {
            Path cache = new File(runtime.environment().get("TMPDIR")).toPath();
            Files.createDirectories(cache);
            Path directory = Files.createTempDirectory(cache, "chdn-document-",
                    PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rwx------")));
            return new Staging(directory);
        } catch (IOException | SecurityException failure) {
            throw new ChdnHostException("host_cache_failed", "Cannot prepare document staging directory",
                    "Check private cache permissions and available storage", failure);
        }
    }
    private static ChdnHostException documentFailure(Throwable failure) {
        return new ChdnHostException("host_document_io_failed", "Cannot read or write selected document",
                "Check document access, provider availability and available storage; retry with a new destination if export is incomplete", failure);
    }
    private static InputStream input(ContentResolver resolver, Uri uri) throws ChdnHostException {
        Objects.requireNonNull(resolver);
        Objects.requireNonNull(uri);
        try {
            InputStream input = resolver.openInputStream(uri);
            if (input == null) throw new IOException("Document provider returned no input stream");
            return input;
        } catch (IOException | SecurityException failure) { throw documentFailure(failure); }
    }
    private static OutputStream output(ContentResolver resolver, Uri uri) throws ChdnHostException {
        try {
            OutputStream output = resolver.openOutputStream(uri, "wt");
            if (output == null) throw new IOException("Document provider returned no output stream");
            return output;
        } catch (IOException | SecurityException failure) { throw documentFailure(failure); }
    }
    private static InputStream descriptorInput(ParcelFileDescriptor descriptor) throws ChdnHostException {
        Objects.requireNonNull(descriptor);
        try { return new ParcelFileDescriptor.AutoCloseInputStream(ParcelFileDescriptor.dup(descriptor.getFileDescriptor())); }
        catch (IOException | SecurityException failure) { throw documentFailure(failure); }
    }
    private static OutputStream descriptorOutput(ParcelFileDescriptor descriptor) throws ChdnHostException {
        Objects.requireNonNull(descriptor);
        try { return new ParcelFileDescriptor.AutoCloseOutputStream(ParcelFileDescriptor.dup(descriptor.getFileDescriptor())); }
        catch (IOException | SecurityException failure) { throw documentFailure(failure); }
    }
    private static final class Staging implements AutoCloseable {
        final Path directory;
        final Path archive;
        Staging(Path directory) { this.directory = directory; this.archive = directory.resolve("archive.tar.gz"); }
        public void close() throws ChdnHostException {
            try {
                // A killed backup can leave an unpublished .pdn-backup-* file.
                // The default walk does not follow symbolic links.
                Files.walkFileTree(directory, new SimpleFileVisitor<Path>() {
                    @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attrs) throws IOException {
                        Files.deleteIfExists(file);
                        return FileVisitResult.CONTINUE;
                    }
                    @Override public FileVisitResult postVisitDirectory(Path dir, IOException failure) throws IOException {
                        if (failure != null) throw failure;
                        Files.delete(dir);
                        return FileVisitResult.CONTINUE;
                    }
                });
            } catch (IOException | SecurityException failure) {
                throw new ChdnHostException("host_cleanup_failed", "Cannot remove document staging files",
                        "Check private cache permissions and remove unused chdn-document directories after operations stop", failure);
            }
        }
    }
}
