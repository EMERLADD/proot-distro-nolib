package id.or.oo.chdn.engine;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

public final class ChdnDownloadCacheInfo {
    private final String path;
    private final long totalBytes;
    private final List<ChdnDownloadCacheEntry> entries;

    ChdnDownloadCacheInfo(String path, long totalBytes, List<ChdnDownloadCacheEntry> entries) {
        this.path = path;
        this.totalBytes = totalBytes;
        this.entries = Collections.unmodifiableList(new ArrayList<>(entries));
    }
    public String getPath() { return path; }
    public long getTotalBytes() { return totalBytes; }
    public List<ChdnDownloadCacheEntry> getEntries() { return entries; }
}
