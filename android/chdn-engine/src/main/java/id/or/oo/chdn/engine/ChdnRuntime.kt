package id.or.oo.chdn.engine

import java.io.File
import java.io.IOException

class ChdnRuntime @JvmOverloads constructor(
    private val host: ChdnHost,
    val rootfsDir: File = File(host.prefixDir, "var/lib/chdn/rootfs"),
    val projectDir: File = File(host.homeDir, "workspace"),
    val configuration: ChdnConfiguration,
) {
    @JvmOverloads
    constructor(
        host: ChdnHost,
        rootfsDir: File = File(host.prefixDir, "var/lib/chdn/rootfs"),
        projectDir: File = File(host.homeDir, "workspace"),
    ) : this(host, rootfsDir, projectDir, ChdnConfiguration())

    fun catalog(): ChdnCatalog = ChdnCatalog(this)

    fun documents(): ChdnDocuments = ChdnDocuments(this)

    val executable: File get() = File(host.nativeLibDir, "libchdn.so")
    private val ownerUid by lazy {
        if (System.getProperty("java.vm.name") == "Dalvik") android.os.Process.myUid().toString()
        else File("/proc/self/status").useLines { lines ->
            lines.first { it.startsWith("Uid:") }.substringAfter(':').trim().substringBefore('\t')
        }
    }

    fun environment(): Map<String, String> = linkedMapOf(
        "APP_PREFIX" to host.prefixDir.absolutePath,
        "APP_HOME" to host.homeDir.absolutePath,
        "APP_PACKAGE" to host.packageName,
        "HOME" to host.homeDir.absolutePath,
        "PATH" to "${File(host.prefixDir, "bin").absolutePath}:/system/bin:/system/xbin",
        "CHDN_ROOTFS_DIR" to rootfsDir.absolutePath,
        "CHDN_EVENT_OWNER_UID" to ownerUid,
        "TMPDIR" to host.cacheDir.absolutePath,
        "TERM" to "xterm-256color",
        "LANG" to "en_US.UTF-8",
    )

    fun command(arguments: List<String>): List<String> {
        require(arguments.isNotEmpty()) { "A chdn command is required" }
        require(arguments.all { '\u0000' !in it }) { "Arguments cannot contain NUL" }
        val words = environment().map { "${it.key}=${it.value}" } + executable.absolutePath + arguments
        return listOf(host.suBinary.absolutePath, "-c", "env " + words.joinToString(" ", transform = ::quote))
    }

    private fun quote(word: String): String {
        require('\u0000' !in word) { "Shell words cannot contain NUL" }
        return "'" + word.replace("'", "'\\''") + "'"
    }

    // The event file is allocated after the runtime creates the su command.
    fun attachEvents(builder: ProcessBuilder, file: File, id: String) {
        val events = mapOf("PDN_EVENT_FILE" to file.absolutePath, "PDN_OPERATION_ID" to id)
        builder.environment().putAll(events)
        builder.environment()["CHDN_EVENT_OWNER_UID"] = ownerUid
        val command = builder.command()
        if (command.size == 3 && command[1] == "-c" && command[2].startsWith("env ")) {
            val assignments = events.entries.joinToString(" ") { quote("${it.key}=${it.value}") }
            command[2] = "env $assignments " + command[2].removePrefix("env ")
        }
    }

    @JvmOverloads
    fun loginArguments(rootfs: File, user: String = configuration.user): List<String> =
        loginArguments(rootfs, ChdnConfiguration(user, configuration.workDir, configuration.binds,
            configuration.environment, configuration.isDanger))

    fun loginArguments(rootfs: File, configuration: ChdnConfiguration): List<String> {
        val args = mutableListOf("login", "--rootfs", rootfs.absolutePath, "--user", configuration.user)
        if (configuration.isDanger) args += "--danger"
        if (configuration.binds.none { it.guestPath == "/workspace" }) {
            val workspace = ChdnBind(projectDir, "/workspace")
            args += listOf("--bind", "${workspace.hostFile.absolutePath}:${workspace.guestPath}")
        }
        for (bind in configuration.binds) args += listOf(if (bind.isReadOnly) "--bind-ro" else "--bind", "${bind.hostFile.absolutePath}:${bind.guestPath}")
        args += listOf("--work-dir", configuration.workDir)
        for ((key, value) in configuration.environment) args += listOf("--env", "$key=$value")
        require(args.all { '\u0000' !in it }) { "Arguments cannot contain NUL" }
        return args
    }

    private fun distroName(name: String): String {
        require(Regex("[A-Za-z0-9_][A-Za-z0-9_.-]*").matches(name)) { "Invalid distro name: $name" }
        return name
    }

    private fun instanceName(name: String): String {
        require(name.length <= 128 && Regex("[A-Za-z0-9_][A-Za-z0-9_.-]*").matches(name)) { "Invalid instance name: $name" }
        return name
    }

    fun version(): ProcessBuilder = processBuilder(listOf("version"))

    @JvmOverloads
    fun list(available: Boolean = false): ProcessBuilder =
        processBuilder(if (available) listOf("list", "--available") else listOf("list"))

    @JvmOverloads
    fun mirrors(name: String? = null): ProcessBuilder =
        processBuilder(if (name == null) listOf("mirrors") else listOf("mirrors", distroName(name)))

    @JvmOverloads
    fun cache(name: String? = null): ProcessBuilder =
        processBuilder(listOf("cache", "list") + (if (name == null) emptyList() else listOf(distroName(name))) + "--json")

    @JvmOverloads
    fun clearCache(name: String? = null): ProcessBuilder =
        processBuilder(listOf("cache", "clear") + (if (name == null) emptyList() else listOf(distroName(name))) + "--yes")

    fun recovery(): ProcessBuilder = processBuilder(listOf("recovery", "list", "--json"))

    @JvmOverloads
    fun clearRecovery(id: String? = null): ProcessBuilder {
        require(id == null || Regex("[0-9a-f]{32}").matches(id)) { "Invalid recovery ID" }
        return processBuilder(listOf("recovery", "clear") + (if (id == null) emptyList() else listOf(id)) + "--yes")
    }

    @JvmOverloads
    fun install(name: String, mirror: String? = null, archive: File? = null): ProcessBuilder {
        val args = mutableListOf("install", distroName(name))
        require(mirror == null || archive == null) { "Choose either a mirror or a local archive" }
        if (mirror != null) {
            require(mirror.isNotBlank() && !mirror.startsWith("-")) { "A mirror name is required" }
            args += listOf("--mirror", mirror)
        }
        if (archive != null) args += listOf("--archive", archive.absolutePath)
        return processBuilder(args)
    }

    @JvmOverloads
    fun installAs(distro: String, instanceName: String, mirror: String? = null, archive: File? = null): ProcessBuilder {
        val args = mutableListOf("install", distroName(distro), "--name", instanceName(instanceName))
        require(mirror == null || archive == null) { "Choose either a mirror or a local archive" }
        if (mirror != null) {
            require(mirror.isNotBlank() && !mirror.startsWith("-")) { "A mirror name is required" }
            args += listOf("--mirror", mirror)
        }
        if (archive != null) args += listOf("--archive", archive.absolutePath)
        return processBuilder(args)
    }

    @JvmOverloads
    fun installCustomArchive(alias: String, archive: File, sha256: String? = null): ProcessBuilder {
        require(archive.path.isNotBlank()) { "An archive path is required" }
        return installCustom(alias, "--archive", archive.absolutePath, sha256)
    }

    @JvmOverloads
    fun installCustomUrl(alias: String, url: String, sha256: String? = null): ProcessBuilder {
        require((url.startsWith("http://") || url.startsWith("https://")) &&
            url.substringAfter("://").firstOrNull()?.let { it !in "/?#" } == true &&
            url.none { it.isISOControl() || it.isWhitespace() }) { "Invalid custom rootfs URL" }
        return installCustom(alias, "--url", url, sha256)
    }

    @JvmOverloads
    fun installCustomFromStdin(alias: String, sha256: String? = null): ProcessBuilder =
        installCustom(alias, "--archive", "-", sha256)

    private fun installCustom(alias: String, option: String, source: String, sha256: String?): ProcessBuilder {
        val args = mutableListOf("install", "custom", "--as", instanceName(alias), option, source)
        if (sha256 != null) {
            require(Regex("[0-9a-fA-F]{64}").matches(sha256)) { "Invalid SHA-256" }
            args += listOf("--sha256", sha256)
        }
        return processBuilder(args)
    }

    @JvmOverloads
    fun installOciImage(alias: String, image: String, mirror: String? = null): ProcessBuilder {
        val args = mutableListOf("install", "oci", "--as", instanceName(alias), "--image", image)
        require(validOciArgument(image)) { "Invalid OCI image" }
        if (mirror != null) {
            require(validOciArgument(mirror)) { "Invalid OCI mirror" }
            if ("://" in mirror) {
                require((mirror.startsWith("http://") || mirror.startsWith("https://")) &&
                    !java.net.URI.create(mirror).host.isNullOrEmpty()) { "Invalid OCI mirror URL" }
            }
            args += listOf("--mirror", mirror)
        }
        return processBuilder(args)
    }

    private fun validOciArgument(value: String): Boolean =
        value.isNotEmpty() && !value.startsWith("-") && value.none { it.isISOControl() || it.isWhitespace() }

    fun installOciArchive(alias: String, archive: File): ProcessBuilder {
        require(archive.path.isNotBlank() && '\u0000' !in archive.path) { "Invalid OCI archive path" }
        return installOci(alias, archive.absolutePath)
    }

    fun installOciFromStdin(alias: String): ProcessBuilder = installOci(alias, "-")

    private fun installOci(alias: String, path: String): ProcessBuilder =
        processBuilder(listOf("install", "oci", "--as", instanceName(alias), "--archive", path))

    fun installFromArchive(name: String, archive: File): ProcessBuilder = install(name, archive = archive)

    fun installFromStdin(name: String): ProcessBuilder =
        processBuilder(listOf("install", distroName(name), "--archive", "-"))

    fun migrateFromPdnArchive(name: String, archive: File): ProcessBuilder =
        processBuilder(listOf("restore", instanceName(name), archive.absolutePath, "--from-pdn"))

    fun migrateFromPdnStdin(name: String): ProcessBuilder =
        processBuilder(listOf("restore", instanceName(name), "-", "--from-pdn"))

    fun cloneInstance(sourceName: String, targetName: String) = clone(sourceName, targetName)

    fun renameInstance(sourceName: String, targetName: String) = rename(sourceName, targetName)

    fun clone(sourceName: String, targetName: String): ProcessBuilder =
        processBuilder(listOf("clone", distroName(sourceName), instanceName(targetName)))

    fun rename(sourceName: String, targetName: String): ProcessBuilder =
        processBuilder(listOf("rename", distroName(sourceName), instanceName(targetName)))

    fun remove(name: String): ProcessBuilder = processBuilder(listOf("remove", distroName(name), "--yes"))

    @JvmOverloads
    fun login(name: String, user: String = configuration.user): ProcessBuilder =
        processBuilder(listOf("login", distroName(name)) + loginArguments(File(rootfsDir, name), user).drop(3))

    @JvmOverloads
    fun login(rootfs: File, user: String = configuration.user): ProcessBuilder = processBuilder(loginArguments(rootfs, user))

    @JvmOverloads
    fun exec(name: String, command: List<String>, user: String = configuration.user): ProcessBuilder {
        require(command.isNotEmpty()) { "A guest command is required" }
        return processBuilder(listOf("exec", distroName(name)) + loginArguments(File(rootfsDir, name), user).drop(3)
            + listOf("--") + command)
    }

    @JvmOverloads
    fun exec(rootfs: File, command: List<String>, user: String = configuration.user): ProcessBuilder {
        require(command.isNotEmpty()) { "A guest command is required" }
        return processBuilder(listOf("exec") + loginArguments(rootfs, user).drop(1) + listOf("--") + command)
    }

    fun login(name: String, configuration: ChdnConfiguration): ProcessBuilder =
        processBuilder(listOf("login", distroName(name)) + loginArguments(File(rootfsDir, name), configuration).drop(3))

    fun login(rootfs: File, configuration: ChdnConfiguration): ProcessBuilder =
        processBuilder(loginArguments(rootfs, configuration))

    fun exec(name: String, command: List<String>, configuration: ChdnConfiguration): ProcessBuilder {
        require(command.isNotEmpty()) { "A guest command is required" }
        return processBuilder(listOf("exec", distroName(name)) + loginArguments(File(rootfsDir, name), configuration).drop(3)
            + listOf("--") + command)
    }

    fun exec(rootfs: File, command: List<String>, configuration: ChdnConfiguration): ProcessBuilder {
        require(command.isNotEmpty()) { "A guest command is required" }
        return processBuilder(listOf("exec") + loginArguments(rootfs, configuration).drop(1) + listOf("--") + command)
    }

    fun backup(name: String, archive: File): ProcessBuilder =
        processBuilder(listOf("backup", distroName(name), archive.absolutePath))

    fun backupToStdout(name: String): ProcessBuilder =
        processBuilder(listOf("backup", distroName(name), "-"))

    fun restoreFromStdin(name: String): ProcessBuilder =
        processBuilder(listOf("restore", distroName(name), "-"))

    fun restore(name: String, archive: File): ProcessBuilder =
        processBuilder(listOf("restore", distroName(name), archive.absolutePath))

    fun config(name: String): ProcessBuilder = processBuilder(listOf("config", distroName(name), "--show"))

    fun clearConfig(name: String): ProcessBuilder = processBuilder(listOf("config", distroName(name), "--clear"))

    fun saveConfig(name: String, options: List<String>): ProcessBuilder {
        require(options.isNotEmpty()) { "Configuration options are required" }
        return processBuilder(listOf("config", distroName(name)) + options)
    }

    fun prepare() {
        for (binary in listOf(executable)) {
            if (!binary.isFile || !binary.canExecute()) {
                throw IOException("Native executable is missing or cannot run: ${binary.name}")
            }
        }
        for (directory in listOf(host.prefixDir, host.homeDir, host.cacheDir, rootfsDir, projectDir)) {
            if (!directory.isDirectory && !directory.mkdirs()) {
                throw IOException("Cannot prepare directory: ${directory.name}")
            }
            if (!directory.canWrite() || !directory.canExecute()) {
                throw IOException("Directory is not writable: ${directory.name}")
            }
        }
    }

    fun processBuilder(arguments: List<String>): ProcessBuilder {
        val command = command(arguments)
        prepare()
        return ProcessBuilder(command).apply {
            directory(host.homeDir)
            environment().putAll(this@ChdnRuntime.environment())
        }
    }
}
