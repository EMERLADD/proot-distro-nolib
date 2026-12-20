package id.or.oo.chdn.engine;

import org.junit.Test;
import java.io.File;
import java.util.*;
import static org.junit.Assert.*;

public class ChdnConfigurationJavaTest {
    @Test public void copiesCollectionsAndValidatesValues() {
        List<ChdnBind> binds = new ArrayList<>();
        binds.add(new ChdnBind(new File("/host with spaces"), "/guest with spaces"));
        Map<String, String> env = new LinkedHashMap<>();
        env.put("LITERAL", "$(echo wrong) a=b");
        ChdnConfiguration config = new ChdnConfiguration("1000:1000", "/guest with spaces", binds, env);
        binds.clear(); env.clear();
        assertEquals("1000:1000", config.getUser());
        assertEquals("/guest with spaces", config.getWorkDir());
        assertEquals(1, config.getBinds().size());
        assertEquals("$(echo wrong) a=b", config.getEnvironment().get("LITERAL"));
        assertThrows(UnsupportedOperationException.class, () -> config.getBinds().clear());
        assertThrows(UnsupportedOperationException.class, () -> config.getEnvironment().clear());
        assertThrows(IllegalArgumentException.class, () -> new ChdnBind(new File("/x:y"), "/guest"));
        assertThrows(IllegalArgumentException.class, () -> new ChdnBind(new File("/x"), "relative"));
        assertThrows(IllegalArgumentException.class, () -> new ChdnConfiguration("a\0b", "/", Collections.emptyList(), Collections.emptyMap()));
        assertThrows(IllegalArgumentException.class, () -> new ChdnConfiguration("root", "relative", Collections.emptyList(), Collections.emptyMap()));
        assertThrows(IllegalArgumentException.class, () -> new ChdnConfiguration("root", "/", Collections.emptyList(), Collections.singletonMap("A=B", "x")));
        assertThrows(IllegalArgumentException.class, () -> new ChdnConfiguration("root", "/", Collections.emptyList(), Collections.singletonMap("A", "x\0y")));
    }
    @org.junit.Test public void kotlinDefaultConstructorAbiIsPreserved() throws Exception {
        org.junit.Assert.assertNotNull(ChdnRuntime.class.getDeclaredConstructor(ChdnHost.class, java.io.File.class,
                java.io.File.class, int.class, Class.forName("kotlin.jvm.internal.DefaultConstructorMarker")));
        org.junit.Assert.assertNotNull(ChdnRuntime.class.getConstructor(ChdnHost.class));
        org.junit.Assert.assertNotNull(ChdnRuntime.class.getConstructor(ChdnHost.class, java.io.File.class));
        org.junit.Assert.assertNotNull(ChdnRuntime.class.getConstructor(ChdnHost.class, java.io.File.class, java.io.File.class));
        org.junit.Assert.assertNotNull(ChdnRuntime.class.getConstructor(ChdnHost.class, ChdnConfiguration.class));
    }
}
