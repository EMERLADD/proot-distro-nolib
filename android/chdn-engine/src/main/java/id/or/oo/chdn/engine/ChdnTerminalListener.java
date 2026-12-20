package id.or.oo.chdn.engine;

public interface ChdnTerminalListener {
    default void onEvent(ChdnEvent event) {}
    default void onOutput(byte[] data) {}
    default void onComplete(ChdnResult result) {}
    default void onFailure(Exception failure) {}
}
