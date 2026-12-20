package id.or.oo.chdn.engine;

public final class ChdnTerminalStatus {
    private final Integer exitCode;
    private final Integer signal;
    private ChdnTerminalStatus(Integer exitCode, Integer signal) {
        this.exitCode = exitCode;
        this.signal = signal;
    }
    public static ChdnTerminalStatus exited(int code) { return new ChdnTerminalStatus(code, null); }
    public static ChdnTerminalStatus signalled(int signal) { return new ChdnTerminalStatus(null, signal); }
    public Integer getExitCode() { return exitCode; }
    public Integer getSignal() { return signal; }
    public boolean isSuccess() { return exitCode != null && exitCode == 0; }
}
