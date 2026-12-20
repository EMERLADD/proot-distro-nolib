package id.or.oo.chdn.engine

import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.io.IOException

class ChdnRuntimeTest {
    @get:Rule val temporary = TemporaryFolder()

    private fun host(base: File = temporary.newFolder("host's folder")): ChdnHost = object : ChdnHost {
        override val suBinary = File(base, "fake su").also { TestHost.script(it, "exec sh -c \"\$2\"") }
        override val nativeLibDir = File(base, "native")
        override val prefixDir = File(base, "prefix")
        override val homeDir = File(base, "home")
        override val cacheDir = File(base, "cache")
        override val packageName = "test.chdn.host"
    }

    private fun binaries(host: ChdnHost) {
        host.nativeLibDir.mkdirs()
        File(host.nativeLibDir, "libchdn.so").apply {
            writeText("fixture")
            assertTrue(setExecutable(true))
        }
    }

    @Test fun usesHostPathsWithoutPackageInference() {
        val host = host()
        val runtime = ChdnRuntime(host)
        assertNotNull(runtime.catalog())
        assertNotNull(runtime.documents())
        val env = runtime.environment()
        assertEquals(File(host.prefixDir, "var/lib/chdn/rootfs"), runtime.rootfsDir)
        assertEquals(File(host.nativeLibDir, "libchdn.so"), runtime.executable)
        assertEquals(host.homeDir.absolutePath, env["HOME"])
        assertEquals(runtime.rootfsDir.absolutePath, env["CHDN_ROOTFS_DIR"])
        assertEquals(host.cacheDir.absolutePath, env["TMPDIR"])
        assertEquals("test.chdn.host", env["APP_PACKAGE"])
    }

    @Test fun acceptsCustomRootfsAndProjectDirectories() {
        val host = host()
        val roots = temporary.newFolder("selected roots")
        val project = temporary.newFolder("selected project")
        val runtime = ChdnRuntime(host, roots, project)
        assertEquals(roots.absolutePath, runtime.environment()["CHDN_ROOTFS_DIR"])
        assertEquals(listOf(
            "login", "--rootfs", File(roots, "Ubuntu").absolutePath,
            "--user", "1000:1000", "--bind", "${project.absolutePath}:/workspace",
            "--work-dir", "/workspace",
        ), runtime.loginArguments(File(roots, "Ubuntu"), "1000:1000"))
    }

    @Test fun preservesArgumentsAndEmptyValues() {
        val runtimeHost = host()
        val runtime = ChdnRuntime(runtimeHost)
        val arguments = listOf("exec", "ubuntu", "--", "/bin/printf", "%s", "two words", "", "a'\"b", "\$HOME")
        binaries(runtimeHost)
        TestHost.script(runtime.executable, "printf '%s\\n' \"\$0\" \"\$@\"")
        assertEquals(listOf(runtime.executable.absolutePath) + arguments, TestHost.argv(runtime.processBuilder(arguments)))
    }

    @Test fun rejectsMissingCommand() {
        assertThrows(IllegalArgumentException::class.java) { ChdnRuntime(host()).command(emptyList()) }
    }

    @Test fun rejectsNulArguments() {
        assertThrows(IllegalArgumentException::class.java) { ChdnRuntime(host()).command(listOf("exec", "a\u0000b")) }
    }

    @Test fun preparesOnlyHostSelectedDirectories() {
        val host = host()
        binaries(host)
        val runtime = ChdnRuntime(host)
        runtime.prepare()
        runtime.prepare()
        for (directory in listOf(host.prefixDir, host.homeDir, host.cacheDir, runtime.rootfsDir, runtime.projectDir)) {
            assertTrue(directory.isDirectory)
        }
        assertFalse(File(temporary.root, "test.chdn.host").exists())
    }

    @Test fun rejectsMissingChdnBeforeCreatingData() {
        val host = host()
        assertThrows(IOException::class.java) { ChdnRuntime(host).prepare() }
        assertFalse(host.prefixDir.exists())
    }

    @Test fun rejectsNonExecutableBinary() {
        val host = host()
        binaries(host)
        File(host.nativeLibDir, "libchdn.so").setExecutable(false, false)
        assertThrows(IOException::class.java) { ChdnRuntime(host).prepare() }
    }

    @Test fun rejectsFileInsteadOfDataDirectory() {
        val host = host()
        binaries(host)
        host.prefixDir.writeText("keep")
        assertThrows(IOException::class.java) { ChdnRuntime(host).prepare() }
        assertEquals("keep", host.prefixDir.readText())
    }

    @Test fun processBuilderKeepsEnvironmentAndArgv() {
        val host = host()
        binaries(host)
        val runtime = ChdnRuntime(host)
        val arguments = listOf("exec", "ubuntu", "--", "/bin/printf", "two words")
        val builder = runtime.processBuilder(arguments)
        assertEquals(runtime.command(arguments), builder.command())
        assertEquals(host.homeDir, builder.directory())
        assertFalse(builder.redirectErrorStream())
    }

    @Test fun convenienceApiKeepsArgvAndWorkspace() {
        val host = host()
        binaries(host)
        val chdn = ChdnRuntime(host)
        assertEquals(chdn.command(listOf("install", "alpine")), chdn.install("alpine").command())
        assertEquals(chdn.command(listOf("remove", "alpine", "--yes")), chdn.remove("alpine").command())
        val root = File(chdn.rootfsDir, "alpine")
        val login = listOf("login", "alpine") + chdn.loginArguments(root).drop(3)
        assertEquals(chdn.command(login), chdn.login("alpine").command())
        assertEquals(chdn.command(chdn.loginArguments(root, "1000:1000")), chdn.login(root, "1000:1000").command())
        val command = listOf("/bin/printf", "%s", "two words", "", "\$HOME", "a'\"b")
        val expected = listOf("exec") + login.drop(1) + listOf("--") + command
        assertEquals(chdn.command(expected), chdn.exec("alpine", command).command())
        assertEquals(chdn.command(listOf("exec") + chdn.loginArguments(root, "1000:1000").drop(1)
            + listOf("--") + command), chdn.exec(root, command, "1000:1000").command())
        assertEquals(host.cacheDir.absolutePath, chdn.install("alpine").environment()["TMPDIR"])
    }

    @Test fun convenienceApiRejectsOptionsAndEmptyCommands() {
        val chdn = ChdnRuntime(host())
        assertThrows(IllegalArgumentException::class.java) { ChdnBind(File("/host"), "/bad:path") }
        assertThrows(IllegalArgumentException::class.java) { ChdnBind(File("/bad\u0000path"), "/guest") }
        assertThrows(IllegalArgumentException::class.java) { ChdnConfiguration("", "/", emptyList(), emptyMap()) }
        assertThrows(IllegalArgumentException::class.java) { chdn.migrateFromPdnStdin("../bad") }
        assertThrows(IllegalArgumentException::class.java) { chdn.exec("demo", emptyList(), ChdnConfiguration()) }
        assertThrows(IllegalArgumentException::class.java) { chdn.exec(File("/root"), emptyList(), ChdnConfiguration()) }
        for (name in listOf("", ".hidden", "../alpine", "--rootfs", "alpine ubuntu", "a\u0000b")) {
            assertThrows(IllegalArgumentException::class.java) { chdn.install(name) }
            assertThrows(IllegalArgumentException::class.java) { chdn.remove(name) }
            assertThrows(IllegalArgumentException::class.java) { chdn.login(name) }
            assertThrows(IllegalArgumentException::class.java) { chdn.exec(name, listOf("/bin/true")) }
        }
        assertThrows(IllegalArgumentException::class.java) { chdn.exec("alpine", emptyList()) }
        assertThrows(IllegalArgumentException::class.java) { chdn.exec(File("/rootfs"), emptyList()) }
    }

    @Test fun execStartsProcessPreservingArgumentsAndExitCode() {
        val host = host()
        binaries(host)
        val shell = if (File("/system/bin/sh").isFile) "/system/bin/sh" else "/bin/sh"
        File(host.nativeLibDir, "libchdn.so").writeText(
            "#!$shell\nprintf '%s\\n' \"\$@\"\nexit 7\n"
        )
        val chdn = ChdnRuntime(host)
        val args = listOf("/bin/printf", "%s", "two words", "", "\$HOME")
        val builder = chdn.exec("alpine", args).redirectErrorStream(true)
        val process = builder.start()
        process.outputStream.close()
        val lines = process.inputStream.bufferedReader().use { it.readLines() }
        assertEquals(listOf("exec", "alpine") + chdn.loginArguments(File(chdn.rootfsDir, "alpine")).drop(3) + "--" + args, lines)
        assertEquals(7, process.waitFor())
    }

    @Test fun managementApiBuildsCommandsAndRejectsConflictingSources() {
        val host = host()
        binaries(host)
        val chdn = ChdnRuntime(host)
        val archive = File(temporary.root, "backup with spaces.tar.gz")
        val cases = listOf(
            chdn.installFromArchive("a", archive) to listOf("install", "a", "--archive", archive.absolutePath),
            chdn.installFromStdin("a") to listOf("install", "a", "--archive", "-"),
            chdn.backupToStdout("a") to listOf("backup", "a", "-"),
            chdn.restoreFromStdin("a") to listOf("restore", "a", "-"),
            chdn.cloneInstance("a", "b") to listOf("clone", "a", "b"),
            chdn.renameInstance("a", "b") to listOf("rename", "a", "b"),
            chdn.migrateFromPdnStdin("a") to listOf("restore", "a", "-", "--from-pdn"),
            chdn.migrateFromPdnArchive("a", archive) to listOf("restore", "a", archive.absolutePath, "--from-pdn"),
            chdn.version() to listOf("version"),
            chdn.cache() to listOf("cache", "list", "--json"),
            chdn.cache("alpine") to listOf("cache", "list", "alpine", "--json"),
            chdn.clearCache() to listOf("cache", "clear", "--yes"),
            chdn.clearCache("ubuntu") to listOf("cache", "clear", "ubuntu", "--yes"),
            chdn.list() to listOf("list"),
            chdn.list(available = true) to listOf("list", "--available"),
            chdn.mirrors() to listOf("mirrors"),
            chdn.mirrors("ubuntu") to listOf("mirrors", "ubuntu"),
            chdn.install("alpine", mirror = "official") to listOf("install", "alpine", "--mirror", "official"),
            chdn.install("alpine", archive = archive) to listOf("install", "alpine", "--archive", archive.absolutePath),
            chdn.backup("alpine", archive) to listOf("backup", "alpine", archive.absolutePath),
            chdn.restore("restored", archive) to listOf("restore", "restored", archive.absolutePath),
            chdn.config("alpine") to listOf("config", "alpine", "--show"),
            chdn.clearConfig("alpine") to listOf("config", "alpine", "--clear"),
            chdn.saveConfig("alpine", listOf("--user", "1000:1000")) to listOf("config", "alpine", "--user", "1000:1000"),
        )
        for ((builder, args) in cases) assertEquals(chdn.command(args), builder.command())
        assertThrows(IllegalArgumentException::class.java) { chdn.install("alpine", "official", archive) }
        assertThrows(IllegalArgumentException::class.java) { chdn.install("alpine", "") }
        assertThrows(IllegalArgumentException::class.java) { chdn.saveConfig("alpine", emptyList()) }
        assertThrows(IllegalArgumentException::class.java) { chdn.mirrors("--help") }
        for (name in listOf("", "../alpine", "--json", "a b", "a\u0000b")) {
            assertThrows(IllegalArgumentException::class.java) { chdn.cache(name) }
            assertThrows(IllegalArgumentException::class.java) { chdn.clearCache(name) }
        }
        assertThrows(IllegalArgumentException::class.java) { chdn.backup("../x", archive) }
        assertThrows(IllegalArgumentException::class.java) { chdn.restore("../x", archive) }
        assertThrows(IllegalArgumentException::class.java) { chdn.config("../x") }
        assertThrows(IllegalArgumentException::class.java) { chdn.clearConfig("../x") }
        assertThrows(IllegalArgumentException::class.java) { chdn.saveConfig("../x", listOf("--user", "root")) }
    }
    @Test fun namedInstallsPreserveSourceOptionsAndValidateAsciiBoundaries() {
        val host = host()
        binaries(host)
        val runtime = ChdnRuntime(host)
        val archive = File(temporary.root, "local archive.tar.gz")
        val name = "A" + "a".repeat(127)
        assertEquals(runtime.command(listOf("install", "alpine", "--name", name)), runtime.installAs("alpine", name).command())
        assertEquals(runtime.command(listOf("install", "alpine", "--name", "ai-python", "--mirror", "official")),
            runtime.installAs("alpine", "ai-python", "official").command())
        assertEquals(runtime.command(listOf("install", "alpine", "--name", "_instance.1", "--archive", archive.absolutePath)),
            runtime.installAs("alpine", "_instance.1", archive = archive).command())
        for (invalid in listOf("", "a".repeat(129), "中文", "é", ".hidden", "--help", "../a", "a b", "a\u0000b", "a\nb")) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installAs("alpine", invalid) }
        }
        assertThrows(IllegalArgumentException::class.java) { runtime.installAs("--help", "alias") }
        assertThrows(IllegalArgumentException::class.java) { runtime.installAs("alpine", "alias", "official", archive) }
        for (mirror in listOf("", " ", "--help", "a\u0000b")) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installAs("alpine", "alias", mirror) }
        }
    }

    @Test fun customInstallsPreserveSourcesAndOptionalDigest() {
        val host = host()
        binaries(host)
        val runtime = ChdnRuntime(host)
        val prefix = listOf("install", "custom", "--as", "_work.1")
        val archive = File("my archive.tar.xz")
        val digest = "aB09".repeat(16)
        val checksum = listOf("--sha256", digest)
        assertEquals(runtime.command(prefix + listOf("--archive", archive.absolutePath) + checksum),
            runtime.installCustomArchive("_work.1", archive, digest).command())
        for (url in listOf("http://example.org/a", "https://example.org/a?x=1&b=2")) {
            val args = prefix + listOf("--url", url)
            assertEquals(runtime.command(args), runtime.installCustomUrl("_work.1", url).command())
            assertEquals(runtime.command(args + checksum), runtime.installCustomUrl("_work.1", url, digest).command())
        }
        val stdin = prefix + listOf("--archive", "-")
        assertEquals(runtime.command(stdin), runtime.installCustomFromStdin("_work.1").command())
        assertEquals(runtime.command(stdin + checksum), runtime.installCustomFromStdin("_work.1", digest).command())
    }

    @Test fun customInstallsValidateBeforeHostPreparation() {
        val runtime = ChdnRuntime(host())
        for (alias in listOf("../work", "--help", "a".repeat(129))) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installCustomFromStdin(alias) }
        }
        for (path in listOf("", "  ", "bad\u0000path")) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installCustomArchive("work", File(path)) }
        }
        for (url in listOf("ftp://host", "https://", "http:///path", "https://?q", "http://a b",
                "https://host\r\n", "https://host\u007f", "http://host\u0085")) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installCustomUrl("work", url) }
        }
        for (digest in listOf("", "a".repeat(63), "a".repeat(65), "g".repeat(64))) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installCustomFromStdin("work", digest) }
        }
    }

    @Test fun ociInstallsPreserveImagesMirrorsAndArchiveSources() {
        val host = host()
        binaries(host)
        val runtime = ChdnRuntime(host)
        val prefix = listOf("install", "oci", "--as", "_work.1")
        val image = "registry.example:5000/team/app:latest"
        val args = prefix + listOf("--image", image)
        assertEquals(runtime.command(args), runtime.installOciImage("_work.1", image).command())
        for (mirror in listOf("local", "http://localhost:5000", "https://mirror.example/cache")) {
            assertEquals(runtime.command(args + listOf("--mirror", mirror)),
                runtime.installOciImage("_work.1", image, mirror).command())
        }
        val archive = File("my image.tar")
        assertEquals(runtime.command(prefix + listOf("--archive", archive.absolutePath)),
            runtime.installOciArchive("_work.1", archive).command())
        assertEquals(runtime.command(prefix + listOf("--archive", "-")),
            runtime.installOciFromStdin("_work.1").command())
    }

    @Test fun ociInstallsValidateBeforeHostPreparation() {
        val runtime = ChdnRuntime(host())
        assertThrows(IllegalArgumentException::class.java) { runtime.installOciImage("../work", "app") }
        assertThrows(IllegalArgumentException::class.java) { runtime.installOciArchive("--help", File("image.tar")) }
        assertThrows(IllegalArgumentException::class.java) { runtime.installOciFromStdin("a".repeat(129)) }
        for (value in listOf("", " ", "-option", "a b", "a\tb", "a\u007f", "a\u0085", "a\u00a0b")) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installOciImage("work", value) }
            assertThrows(IllegalArgumentException::class.java) { runtime.installOciImage("work", "app", value) }
        }
        for (mirror in listOf("ftp://host", "https://", "http:///path", "https://?q", "http://:80", "https://user@")) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installOciImage("work", "app", mirror) }
        }
        for (path in listOf("", "  ", "bad\u0000path")) {
            assertThrows(IllegalArgumentException::class.java) { runtime.installOciArchive("work", File(path)) }
        }
    }

    @Test fun cloneAndRenameBuildIndependentLiteralCommands() {
        val host = host()
        binaries(host)
        val runtime = ChdnRuntime(host)
        val legacy = "a".repeat(129)
        val boundary = "_" + "a".repeat(127)
        for ((builder, arguments) in listOf(
            runtime.clone("ai-python", "ai-python-test") to listOf("clone", "ai-python", "ai-python-test"),
            runtime.rename("ai-python", "workspace.1") to listOf("rename", "ai-python", "workspace.1"),
            runtime.clone(legacy, boundary) to listOf("clone", legacy, boundary),
            runtime.rename(legacy, boundary) to listOf("rename", legacy, boundary),
        )) {
            assertEquals(runtime.command(arguments), builder.command())
            assertEquals(host.homeDir, builder.directory())
            assertEquals(runtime.rootfsDir.absolutePath, builder.environment()["CHDN_ROOTFS_DIR"])
            assertFalse(builder.redirectErrorStream())
        }
    }

    @Test fun cloneAndRenameValidateBothNamesBeforePreparingDirectories() {
        val host = host()
        val runtime = ChdnRuntime(host)
        val invalidNames = listOf("", "../root", ".hidden", "--option", "a b", "a\u0000b", "a\nb", "中文", "é")
        for (name in invalidNames) {
            assertThrows(IllegalArgumentException::class.java) { runtime.clone(name, "target") }
            assertThrows(IllegalArgumentException::class.java) { runtime.rename(name, "target") }
        }
        for (name in invalidNames + "a".repeat(129)) {
            assertThrows(IllegalArgumentException::class.java) { runtime.clone("source", name) }
            assertThrows(IllegalArgumentException::class.java) { runtime.rename("source", name) }
        }
        assertFalse(host.prefixDir.exists())
        assertFalse(host.homeDir.exists())
    }

    @Test fun dangerRequiresExplicitOptOut() {
        val host = host()
        binaries(host)
        val root = File(host.homeDir, "demo")
        val defaults = ChdnConfiguration()
        val enabled = defaults.withDanger(true)
        val runtime = ChdnRuntime(host, root.parentFile!!, File(host.homeDir, "project"), enabled)
        assertFalse(defaults.isDanger)
        assertFalse("--danger" in runtime.loginArguments(root, defaults))
        assertTrue("--danger" in runtime.loginArguments(root, enabled))
        assertEquals(1, runtime.loginArguments(root, "1000").count { it == "--danger" })
        assertFalse("--danger" in runtime.loginArguments(root, enabled.withDanger(false)))
    }

    @Test fun configurationUsesLiteralArgvAndWholeOperationOverrides() {
        val host = host()
        binaries(host)
        val binds = mutableListOf(ChdnBind(File("/host's folder"), "/guest with spaces"))
        val environment = linkedMapOf("VALUE" to "$(echo x) a=b", "EMPTY" to "")
        val configuration = ChdnConfiguration("1000:1000", "/guest with spaces", binds, environment)
        val runtime = ChdnRuntime(host, File(host.prefixDir, "roots"), File(host.homeDir, "project"), configuration)
        binds.clear()
        environment.clear()
        val root = File(runtime.rootfsDir, "alpine")
        val options = listOf("--user", "1000:1000", "--bind", "${runtime.projectDir.absolutePath}:/workspace",
            "--bind", "/host's folder:/guest with spaces", "--work-dir", "/guest with spaces",
            "--env", "VALUE=$(echo x) a=b", "--env", "EMPTY=")
        assertEquals(listOf("login", "--rootfs", root.absolutePath) + options, runtime.loginArguments(root))
        assertEquals(runtime.command(listOf("login", "alpine") + options), runtime.login("alpine").command())
        assertEquals(runtime.command(listOf("exec", "alpine") + options + listOf("--", "/bin/printf", "a b")),
            runtime.exec("alpine", listOf("/bin/printf", "a b")).command())
        assertEquals("root", runtime.loginArguments(root, "root")[4])
        assertTrue(runtime.loginArguments(root, "root").contains("VALUE=$(echo x) a=b"))
        val selected = ChdnConfiguration("root", "/workspace", listOf(ChdnBind(File("/new mount"), "/workspace", true)), emptyMap())
        val selectedArgs = listOf("login", "--rootfs", root.absolutePath, "--user", "root", "--bind-ro", "/new mount:/workspace", "--work-dir", "/workspace")
        assertEquals(selectedArgs, runtime.loginArguments(root, selected))
        assertEquals(runtime.command(selectedArgs), runtime.login(root, selected).command())
        assertEquals(runtime.command(listOf("login", "alpine") + selectedArgs.drop(3)), runtime.login("alpine", selected).command())
        assertEquals(runtime.command(listOf("exec") + selectedArgs.drop(1) + listOf("--", "/bin/true")), runtime.exec(root, listOf("/bin/true"), selected).command())
        assertEquals(runtime.command(listOf("exec", "alpine") + selectedArgs.drop(3) + listOf("--", "/bin/true")), runtime.exec("alpine", listOf("/bin/true"), selected).command())
        assertFalse(runtime.login(root, selected).environment().containsKey("VALUE"))
        assertThrows(IllegalArgumentException::class.java) { runtime.exec(root, emptyList(), selected) }
        assertThrows(IllegalArgumentException::class.java) { runtime.exec("alpine", emptyList(), selected) }
        assertThrows(IllegalArgumentException::class.java) { runtime.loginArguments(root, "a\u0000b") }
    }

}
