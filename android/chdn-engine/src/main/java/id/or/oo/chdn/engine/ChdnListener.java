package id.or.oo.chdn.engine;

public interface ChdnListener {
    default void onEvent(ChdnEvent event) {}
    default void onStdout(byte[] data) {}
    default void onStderr(byte[] data) {}
    default void onComplete(ChdnResult result) {}
    default void onFailure(Exception failure) {}
}
