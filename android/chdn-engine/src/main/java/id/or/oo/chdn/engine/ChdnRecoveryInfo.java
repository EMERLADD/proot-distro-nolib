package id.or.oo.chdn.engine;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

public final class ChdnRecoveryInfo {
    private final String path;
    private final List<ChdnRecoveryEntry> entries;
    ChdnRecoveryInfo(String path, List<ChdnRecoveryEntry> entries) {
        this.path = path;
        this.entries = Collections.unmodifiableList(new ArrayList<>(entries));
    }
    public String getPath() { return path; }
    public List<ChdnRecoveryEntry> getEntries() { return entries; }
}
