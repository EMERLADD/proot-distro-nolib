package id.or.oo.chdn.engine;

import java.io.File;
import java.util.Objects;

public final class ChdnBind {
    private final File hostFile;
    private final String guestPath;

    private final boolean readOnly;

    public ChdnBind(File hostFile, String guestPath) {
        this(hostFile, guestPath, false);
    }

    public boolean isReadOnly() { return readOnly; }

    public ChdnBind(File hostFile, String guestPath, boolean readOnly) {
        this.readOnly = readOnly;
        this.hostFile = Objects.requireNonNull(hostFile).getAbsoluteFile();
        this.guestPath = ChdnConfiguration.absolutePath(guestPath);
        if (this.hostFile.getPath().indexOf('\0') >= 0 || this.hostFile.getPath().contains(":")) {
            throw new IllegalArgumentException("Bind host paths cannot contain NUL or colon");
        }
        if (guestPath.contains(":")) throw new IllegalArgumentException("Bind guest paths cannot contain colon");
    }

    public File getHostFile() { return hostFile; }
    public String getGuestPath() { return guestPath; }
}
