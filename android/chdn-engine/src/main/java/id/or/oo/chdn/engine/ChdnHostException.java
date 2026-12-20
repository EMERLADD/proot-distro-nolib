package id.or.oo.chdn.engine;

import java.io.IOException;
import java.util.Objects;

public final class ChdnHostException extends IOException {
    private final String code;
    private final String suggestion;

    public ChdnHostException(String code, String message, String suggestion, Throwable cause) {
        super(message, cause);
        this.code = Objects.requireNonNull(code);
        this.suggestion = Objects.requireNonNull(suggestion);
    }

    public String getCode() { return code; }
    public String getSuggestion() { return suggestion; }
}
