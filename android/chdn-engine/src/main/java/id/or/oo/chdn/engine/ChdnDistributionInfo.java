package id.or.oo.chdn.engine;

public final class ChdnDistributionInfo {
    private final String name;
    private final String version;
    private final String architecture;
    private final Long downloadSize;
    private final String rootfs;
    private final ChdnInstanceInfo instance;

    ChdnDistributionInfo(String name, String version, String architecture, Long downloadSize, String rootfs) {
        this(name, version, architecture, downloadSize, rootfs, null);
    }
    ChdnDistributionInfo(String name, String version, String architecture, Long downloadSize, String rootfs, ChdnInstanceInfo instance) {
        this.instance = instance;
        this.name = name;
        this.version = version;
        this.architecture = architecture;
        this.downloadSize = downloadSize;
        this.rootfs = rootfs;
    }
    public ChdnInstanceInfo getInstance() { return instance; }
    public String getName() { return name; }
    public String getVersion() { return version; }
    public String getArchitecture() { return architecture; }
    public Long getDownloadSize() { return downloadSize; }
    public String getRootfs() { return rootfs; }
}
