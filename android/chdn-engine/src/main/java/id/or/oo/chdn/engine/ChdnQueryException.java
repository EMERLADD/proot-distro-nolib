package id.or.oo.chdn.engine;

import java.io.IOException;

public final class ChdnQueryException extends IOException {
    private final ChdnResult result;
    public ChdnQueryException(ChdnResult result) {
        super(result.getMessage() == null ? "CHDN metadata query failed: " + result.getOutcome() : result.getMessage());
        this.result = result;
    }
    public ChdnResult getResult() { return result; }
}
