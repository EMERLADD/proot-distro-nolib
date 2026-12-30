#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cli/pdn_config.h"
#include "cli/pdn_dir.h"
#include "cli/pdn_events.h"
#include "cli/pdn_json.h"
#include "cli/pdn_instance.h"
#ifdef PDN_CHROOT_ONLY
#include <limits.h>

#include "cli/pdn_chroot.h"
#define PDN_VERSION_ONLY
#include "cli/proot.h"

/* Set only during unprivileged CLI argument validation. */
static int checking;
#else
#include "cli/pdn_exec_policy.h"
#endif

#ifdef PDN_WITH_INSTALL
int pdn_install_as(const char *name, const char *local_archive, const char *mirror_name, const char *alias, const char *url, const char *sha256, const char *image);
int pdn_mirrors(const char *name);
int pdn_available(void);
int pdn_cache(const char *name, int clearing, int json, int yes);
int pdn_recovery(const char *id, int clearing, int json);
int pdn_available_json(void);
int pdn_mirrors_json(const char *name);
int pdn_archive(const char *name, const char *file, int restoring, int from_pdn);
int pdn_clone(const char *source, const char *target);
int pdn_rename(const char *source, const char *target);
#endif

#ifndef PDN_CHROOT_ONLY
int proot_main(int argc, char *const argv[]);
#endif
int pdn_remove(const char *requested, int yes);

static int fail(const char *message, const char *value)
{
    fprintf(stderr, PDN_MANAGER ": %s: %s\n", message, value);
    pdn_events_problem("invalid_argument", message, "Check the selected rootfs and arguments; see pdn help");
    return 2;
}

#ifndef PDN_CHROOT_ONLY
/* Per invocation, never read policy from a guest-controlled environment/file. */
PdnExecRule pdn_exec_rules[PDN_EXEC_RULE_LIMIT];
unsigned pdn_exec_rule_count;
int pdn_auto_accel;

static int policy_path(const char *path)
{
    if (!path || path[0] != '/' || strlen(path) > 512) return 0;
    if (!strcmp(path, "/")) return 1;
    const char *part = path + 1;
    while (*part) {
        const char *end = strchr(part, '/');
        size_t length = end ? (size_t)(end - part) : strlen(part);
        if (!length || (length == 1 && part[0] == '.') ||
            (length == 2 && part[0] == '.' && part[1] == '.')) return 0;
        if (!end) return 1;
        part = end + 1;
    }
    return 0;
}

static int policy_command(const char *name)
{
    size_t length = strlen(name);
    if (!length || length > 128 || name[0] == '-') return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '_' || *p == '.' || *p == '+' || *p == '-' || *p == '@')) return 0;
    return 1;
}

#endif
static int coded_fail(const char *code, const char *message, const char *value)
{
    fprintf(stderr, PDN_MANAGER ": %s: %s\n", message, value);
    const char *advice = !strcmp(code, "operation_busy") ? "Wait for the operation to finish or exit the rootfs sessions, then retry" :
        !strcmp(code, "lock_failed") ? "Check filesystem locking support and permissions; inspect stderr" :
        !strcmp(code, "out_of_memory") ? "Free memory and retry" :
        !strcmp(code, "name_ambiguous") ? "Use --rootfs with an explicit path or choose distinct rootfs names" :
        !strcmp(code, "directory_missing") ? "Install the distro or select an existing rootfs parent directory" :
        "Check the selected paths and retry";
    pdn_events_problem(code, message, advice);
    return 2;
}

static const char *directory_code(int code, const char *missing)
{
    if (code == ENOENT) return missing;
    if (code == ENOTDIR) return "directory_not_directory";
    if (code == EACCES || code == EPERM) return "directory_permission";
    if (code == EROFS) return "directory_read_only";
    return NULL;
}

static int root_error(const char *message, const char *value, int code)
{
    fprintf(stderr, PDN_MANAGER ": %s: %s\n", message, value);
    const char *classification = directory_code(code, "rootfs_missing");
    char detail[1024];
    snprintf(detail, sizeof(detail), "%s: %s", value, message);
    if (classification)
        pdn_events_problem(classification, detail, "Check " PDN_ROOTFS_ENV " or --rootfs; install the distro and select an accessible Linux rootfs directory");
    else pdn_events_system_problem("directory_unavailable", detail,
        "Check " PDN_ROOTFS_ENV " or --rootfs; install the distro and select an accessible Linux rootfs directory", code);
    return 2;
}

static int equal(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y) return 0;
    }
    return *a == *b;
}

static char *join(const char *a, const char *b)
{
    char *result;
    if (asprintf(&result, "%s/%s", a, b) < 0) {
        perror("pdn");
        pdn_events_problem("out_of_memory", "Could not allocate startup paths", "Free memory and retry");
        pdn_events_finish(2);
        exit(2);
    }
    return result;
}

static const char *nonempty(const char *name)
{
    const char *value = getenv(name);
    return value && *value ? value : NULL;
}

#ifndef PDN_CHROOT_ONLY
static int temp_error(const char *path, const char *source, int code)
{
    fprintf(stderr, PDN_MANAGER ": temporary directory unavailable: %s: %s (errno=%d)\n",
            path, strerror(code), code);
    fprintf(stderr, PDN_MANAGER ": temporary directory selected by %s.\n", source);
    if (code == ENOENT)
        fputs(PDN_MANAGER ": create this directory with mkdir -p before retrying.\n", stderr);
    fputs(PDN_MANAGER ": set PROOT_TMP_DIR to an existing writable directory with search permission.\n", stderr);
    const char *classification = directory_code(code, "directory_missing");
    char detail[1024];
    const char *advice = code == ENOENT ? "Create the selected temporary directory with mkdir -p, then retry" :
        "Set PROOT_TMP_DIR to an existing writable directory with search permission";
    snprintf(detail, sizeof(detail), "%s: %s", path, strerror(code));
    if (classification) pdn_events_problem(classification, detail, advice);
    else pdn_events_system_problem("directory_unavailable", detail, advice, code);
    return 2;
}

#endif
static int help(void)
{
#ifndef PDN_CHROOT_ONLY
    puts("pdn - proot-distro-nolib\n"
#else
    puts("chdn - chroot-distro-nolib (login and exec require root and a trusted rootfs)\n"
#endif
         "Usage:\n"
#ifdef PDN_WITH_INSTALL
         "  " PDN_MANAGER " install oci --as NAME --archive PATH|-\n"
         "  " PDN_MANAGER " install oci --as NAME --image REF [--mirror HOST|URL]\n"
         "  " PDN_MANAGER " install custom --as NAME (--archive PATH|- | --url URL) [--sha256 HEX]\n"
         "  " PDN_MANAGER " install DISTRO [--name INSTANCE] [--mirror NAME|auto | --archive PATH]\n"
         "  " PDN_MANAGER " mirrors [NAME] [--json]\n  " PDN_MANAGER " list --available [--json]\n"
         "  " PDN_MANAGER " backup NAME FILE.tar.gz|-\n  " PDN_MANAGER " restore NAME FILE.tar.gz|-"
#ifdef PDN_CHROOT_ONLY
         " [--from-pdn]"
#endif
         "\n"
         "  " PDN_MANAGER " clone SOURCE TARGET\n  " PDN_MANAGER " rename SOURCE TARGET\n"
         "  " PDN_MANAGER " cache list [DISTRO] [--json]\n  " PDN_MANAGER " cache clear [DISTRO] --yes\n"
         "  " PDN_MANAGER " recovery list [--json]\n  " PDN_MANAGER " recovery clear [ID] --yes\n"
#endif
         "  " PDN_MANAGER " login NAME|--rootfs PATH [OPTIONS] [-- COMMAND ARG...]\n"
         "  " PDN_MANAGER " exec NAME|--rootfs PATH [OPTIONS] -- COMMAND ARG...\n"
         "  " PDN_MANAGER " config NAME|--rootfs PATH [--show | --clear | OPTIONS]\n"
         "  OPTIONS: --bind/-b HOST[:GUEST], --env/-e KEY=VALUE (repeatable),\n"
         "           --user/-u NAME|UID[:GID], --work-dir/-w /GUEST/PATH\n"
#ifndef PDN_CHROOT_ONLY
         "           --deny-exec /PROGRAM, --exec-cwd /PROGRAM /DIRECTORY (repeatable)\n"
         "           --deny-command NAME, --command-cwd NAME /DIRECTORY (repeatable)\n"
#else
         "           --bind-ro HOST[:GUEST] (read-only kernel bind)\n"
         "  Login/exec: hardened by default (minimal /dev, read-only /sys, limited capabilities).\n"
         "              --danger restores host /dev, writable /sys and full capabilities.\n"
#endif
         "  Login/exec: --no-config bypasses saved defaults.\n"
         "  Config replaces all saved options; no options shows defaults as JSON.\n"
         "  " PDN_MANAGER " list [--json] (alias: ls)\n"
         "  " PDN_MANAGER " uninstall NAME [--yes | -y] (alias: remove)\n"
         "  " PDN_MANAGER " version\n"
#ifndef PDN_CHROOT_ONLY
         "  " PDN_MANAGER " proot [PROOT OPTIONS...]\n\n"
#endif
         "Rootfs directory: " PDN_ROOTFS_ENV " or $HOME/" PDN_ROOTFS_DEFAULT "\n"
         "Names and commands ignore ASCII case; paths and guest arguments do not.\n"
         "Use -- /bin/sh -c 'COMMAND' for shell expressions.\n"
#ifdef PDN_WITH_INSTALL
         "Built-ins: alpine, ubuntu, debian, arch (ARM64); --archive requires the pinned tar.gz.\n"
         "Custom: tar, tar.gz, tar.xz or tar.zst via HTTP(S) or --archive (use - for stdin)."
#else
         "Rootfs must already be extracted."
#endif
    );
    return 0;
}

char *pdn_rootfs_base(void)
{
    const char *base = nonempty(PDN_ROOTFS_ENV);
    if (base) return strdup(base);
    base = nonempty("HOME");
    return base ? join(base, PDN_ROOTFS_DEFAULT) : NULL;
}

static int valid_name(const char *name)
{
    const unsigned char *p = (const unsigned char *)name;
    if (!*p || *p == '.') return 0;
    for (; *p; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
              (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.'))
            return 0;
    }
    return 1;
}

static int directory(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int parse_bind(const char *spec, char **binding)
{
    const char *colon = strchr(spec, ':');
    char *host, *resolved;
    struct stat st;
    int result;
    if (!*spec || colon == spec) return fail("missing bind host", spec);
    if (colon && !colon[1]) return fail("missing bind destination", spec);
    if (colon && (colon[1] != '/' || strchr(colon + 1, ':')))
        return fail("bind destination must be an absolute path without colons", spec);
    if (spec[strlen(spec) - 1] == '!' || (colon && colon[-1] == '!'))
        return fail("bind ! suffix is unsupported", spec);
#ifdef PDN_CHROOT_ONLY
    if (checking) return 0;
#endif
    host = colon ? strndup(spec, (size_t)(colon - spec)) : strdup(spec);
    if (!host) return coded_fail("out_of_memory", "out of memory", "bind");
    resolved = realpath(host, NULL);
    int saved = errno;
    free(host);
    if (!resolved) {
        fprintf(stderr, PDN_MANAGER ": bind host unavailable: %s\n", spec);
        char detail[1024];
        snprintf(detail, sizeof(detail), "%s: %s", spec, strerror(saved));
        if (saved == ENOENT) pdn_events_problem("bind_source_missing", detail, "Select an existing accessible bind source");
        else pdn_events_system_problem("bind_source_unavailable", detail, "Select an existing accessible bind source", saved);
        return 2;
    }
    if (strchr(resolved, ':') || resolved[strlen(resolved) - 1] == '!') {
        free(resolved);
        return fail("bind host contains unsupported syntax", spec);
    }
    if (stat(resolved, &st) < 0) {
        int saved = errno;
        free(resolved);
        fprintf(stderr, PDN_MANAGER ": bind host must be a directory or regular file: %s\n", spec);
        char detail[1024];
        snprintf(detail, sizeof(detail), "%s: %s", spec, strerror(saved));
        if (saved == ENOENT) pdn_events_problem("bind_source_missing", detail, "Select an existing accessible bind source");
        else pdn_events_system_problem("bind_source_unavailable", detail, "Select an existing accessible bind source", saved);
        return 2;
    }
    if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode)) {
        free(resolved);
        return coded_fail("bind_source_unavailable", "bind host must be a directory or regular file", spec);
    }
    result = asprintf(binding, "%s:%s", resolved, colon ? colon + 1 : resolved);
    free(resolved);
    if (result < 0) { *binding = NULL; return coded_fail("out_of_memory", "out of memory", "bind"); }
    return 0;
}

static int resolve_root(int argc, char *const argv[], char **root, int *command)
{
    char *base = NULL, *candidate = NULL;
    const char *requested;
    int result = 0;
    if (argc < 3) return fail("missing rootfs", "use NAME or --rootfs PATH");
    if (equal(argv[2], "--rootfs")) {
        if (argc < 4 || !*argv[3]) return fail("missing path", "--rootfs");
        requested = argv[3];
        *command = 4;
#ifdef PDN_CHROOT_ONLY
        if (checking) return 0;
#endif
        candidate = strdup(requested);
    } else {
        DIR *dir;
        struct dirent *entry;
        requested = argv[2];
        if (!valid_name(requested)) return fail("invalid name", requested);
#ifdef PDN_CHROOT_ONLY
        if (checking) { *command = 3; return 0; }
#endif
        base = pdn_rootfs_base();
        if (!base) return coded_fail(nonempty(PDN_ROOTFS_ENV) || nonempty("HOME") ? "out_of_memory" : "invalid_argument", "set " PDN_ROOTFS_ENV " or HOME", requested);
        dir = opendir(base);
        if (!dir) {
            int saved = errno;
            if (saved == ENOENT) result = coded_fail("directory_missing", strerror(saved), base);
            else result = root_error(strerror(saved), base, saved);
            free(base);
            return result;
        }
        for (;;) {
            errno = 0;
            entry = readdir(dir);
            if (!entry) {
                if (errno) {
                    int saved = errno;
                    result = root_error(strerror(saved), base, saved);
                    closedir(dir); free(candidate); free(base);
                    return result;
                }
                break;
            }
            if (!equal(entry->d_name, requested)) continue;
            if (candidate) {
                closedir(dir); free(candidate); free(base);
                return coded_fail("name_ambiguous", "ambiguous name; use --rootfs", requested);
            }
            candidate = join(base, entry->d_name);
        }
        closedir(dir);
        free(base);
        if (!candidate) return root_error("rootfs not found", requested, ENOENT);
        *command = 3;
    }
    if (!candidate) return coded_fail("out_of_memory", "out of memory", requested);
    *root = realpath(candidate, NULL);
    int saved = errno;
    free(candidate);
    if (!*root) return root_error(strerror(saved), requested, saved);
    struct stat st;
    if (stat(*root, &st) < 0) result = root_error("rootfs must be a Linux directory other than /", requested, errno);
    else if (!S_ISDIR(st.st_mode)) result = coded_fail("directory_not_directory", "rootfs must be a Linux directory other than /", requested);
    else if (!strcmp(*root, "/")) result = fail("rootfs must be a Linux directory other than /", requested);
    return result;
}

#ifdef PDN_CHROOT_ONLY
/* execve strings cannot contain embedded NULs. Quote for one shell parse. */
static void shell_word(FILE *out, const char *value)
{
    fputc('\'', out);
    for (; *value; value++) {
        if (*value == '\'') fputs("'\\''", out);
        else fputc(*value, out);
    }
    fputc('\'', out);
}

static int flag_is(const char *key, const char *expected)
{
    const char *value = getenv(key);
    return value && !strcmp(value, expected);
}

static const char *elevate(int argc, char *const argv[])
{
    static const char *const keys[] = {
        "HOME", "TMPDIR", "TERM", "LANG", "PDN_EVENT_FILE", "PDN_OPERATION_ID",
        "PDN_OCI_USERNAME", "PDN_OCI_PASSWORD", "PDN_OCI_TOKEN",
        "HTTP_PROXY", "HTTPS_PROXY", "NO_PROXY", "http_proxy", "https_proxy",
        "no_proxy", "SSL_CERT_FILE", "SSL_CERT_DIR", "CHDN_EVENT_OWNER_UID"
    };
    static const char *const paths[] = {
        "/system/bin/su", "/sbin/su", "/su/bin/su", "/vendor/bin/su"
    };
    if (flag_is("CHDN_AUTO_SU_ATTEMPTED", "1")) return "su did not grant root";
    if (flag_is("CHDN_NO_AUTO_SU", "1") || flag_is("CHDN_AUTO_SU", "0"))
        return "automatic su disabled";

    char exe[PATH_MAX + 1], *command = NULL;
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe));
    if (n > PATH_MAX) return "executable path too long";
    if (n > 0) exe[n] = 0;
    char *base = pdn_rootfs_base();
    if (!base && (nonempty(PDN_ROOTFS_ENV) || nonempty("HOME"))) return "out of memory";
    if (!base && !(argc >= 4 && equal(argv[2], "--rootfs") &&
                   (equal(argv[1], "login") || equal(argv[1], "exec") || equal(argv[1], "config"))))
        return "set CHDN_ROOTFS_DIR or HOME";

    size_t length = 0;
    FILE *out = open_memstream(&command, &length);
    if (!out) { free(base); return "cannot allocate su command"; }
    fputs("exec /system/bin/env CHDN_AUTO_SU_ATTEMPTED=1", out);
    if (base) {
        fputs(" CHDN_ROOTFS_DIR=", out);
        shell_word(out, base);
        free(base);
    }
    if (!getenv("CHDN_EVENT_OWNER_UID"))
        fprintf(out, " CHDN_EVENT_OWNER_UID=%lu", (unsigned long)getuid());
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        const char *value = getenv(keys[i]);
        if (!value) continue;
        fprintf(out, " %s=", keys[i]);
        shell_word(out, value);
    }
    for (int i = 0; i < argc; i++) {
        fputc(' ', out);
        shell_word(out, !i && n > 0 ? exe : argv[i]);
    }
    int failed = ferror(out);
    if (fclose(out) || failed) { free(command); return "cannot build su command"; }

    /* Create new event files as the caller. Root validates the empty channel. */
    const char *events = nonempty("PDN_EVENT_FILE");
    if (events) {
        int fd = open(events, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
        if (fd >= 0) close(fd);
        else if (errno != EEXIST) { free(command); return "event channel unavailable"; }
    }
    const char *su = nonempty("CHDN_SU_BIN");
    for (size_t i = 0; !su && i < sizeof(paths) / sizeof(paths[0]); i++)
        if (!access(paths[i], X_OK)) su = paths[i];
    char *args[] = {"su", "-c", command, NULL};
    if (su) execv(su, args);
    else execvp("su", args);
    int saved = errno;
    free(command);
    return strerror(saved);
}

enum { NEED_ROOT = -1 };
#define REQUIRE_ROOT() do { if (checking) return NEED_ROOT; } while (0)
#else
#define REQUIRE_ROOT() ((void)0)
#endif

int pdn_login(int argc, char *const argv[])
{
    char *root = NULL, *temp = NULL;
#ifndef PDN_CHROOT_ONLY
    const char *tmp;
    int n = 0, shell_override = 0;
#endif
    char **args = NULL;
    int command = 0, result, rootfd = -1, i;
    int require_command = equal(argv[1], "exec"), config = equal(argv[1], "config");
    int no_config = 0, action = 0, option_count = 0;
    PdnOptions options = {0}, cli = {0};
    PdnIdentity identity = {0};
    if (argc == 3 && (equal(argv[2], "--help") || equal(argv[2], "-h"))) return help();
#ifndef PDN_CHROOT_ONLY
    pdn_exec_rule_count = 0;
#endif
    result = resolve_root(argc, argv, &root, &command);
    if (result) goto done;
    while (command < argc && strcmp(argv[command], "--") != 0) {
        const char *option = argv[command++];
        char kind = 0, *binding = NULL;
#ifndef PDN_CHROOT_ONLY
        if (!config && (equal(option, "--deny-exec") || equal(option, "--exec-cwd") ||
                        equal(option, "--deny-command") || equal(option, "--command-cwd"))) {
            int named = equal(option, "--deny-command") || equal(option, "--command-cwd");
            int values = equal(option, "--exec-cwd") || equal(option, "--command-cwd") ? 2 : 1;
            if (pdn_exec_rule_count == PDN_EXEC_RULE_LIMIT || command + values > argc ||
                !(named ? policy_command(argv[command]) : policy_path(argv[command])) ||
                (values == 2 && !policy_path(argv[command + 1]))) {
                result = fail("invalid execution rule: use normalized absolute paths or a simple command name (max 128 rules)", option);
                goto done;
            }
            pdn_exec_rules[pdn_exec_rule_count].command = named;
            pdn_exec_rules[pdn_exec_rule_count].program = argv[command++];
            pdn_exec_rules[pdn_exec_rule_count++].cwd = values == 2 ? argv[command++] : NULL;
            continue;
        }
#endif
        if (equal(option, "--bind") || equal(option, "-b")) kind = 'b';
#ifdef PDN_CHROOT_ONLY
        else if (!config && equal(option, "--danger")) { options.danger = 1; continue; }
        else if (equal(option, "--bind-ro")) kind = 'r';
#endif
        else if (equal(option, "--env") || equal(option, "-e")) kind = 'e';
        else if (equal(option, "--user") || equal(option, "-u")) kind = 'u';
        else if (equal(option, "--work-dir") || equal(option, "-w")) kind = 'w';
        else if (!config && equal(option, "--no-config")) { no_config = 1; continue; }
        else if (config && (equal(option, "--show") || equal(option, "--clear"))) {
            if (action || option_count) { result = fail("config actions cannot be combined", option); goto done; }
            action = equal(option, "--show") ? 1 : 2;
            continue;
        } else { result = fail("unexpected startup option", option); goto done; }
        if (action || command == argc || !strcmp(argv[command], "--")) {
            result = fail("missing value or incompatible config action", option);
            goto done;
        }
        if (kind == 'b' || kind == 'r') {
            result = parse_bind(argv[command++], &binding);
            if (!result && binding) result = pdn_option_add(&cli, kind, binding);
            free(binding);
        } else result = pdn_option_add(&cli, kind, argv[command++]);
        if (result) goto done;
        option_count++;
    }
    if (config) {
        if (command < argc) { result = fail("config cannot save a guest command", "--"); goto done; }
        if (!action && !option_count) action = 1;
    } else if (command < argc) {
        if (++command == argc) { result = fail("missing guest command", "--"); goto done; }
    } else if (require_command) {
        result = fail("missing guest command", "exec requires -- COMMAND ARG...");
        goto done;
    }
#ifdef PDN_CHROOT_ONLY
    if (checking) { result = NEED_ROOT; goto done; }
#endif
    rootfd = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (rootfd < 0) {
        result = root_error("rootfs unavailable or locked by another operation", root, errno);
        goto done;
    }
    if (flock(rootfd, (config && action != 1 ? LOCK_EX : LOCK_SH) | LOCK_NB) < 0) {
        int saved = errno;
        if (saved == EWOULDBLOCK || saved == EAGAIN)
            result = coded_fail("operation_busy", "rootfs unavailable or locked by another operation", root);
        else {
            fprintf(stderr, PDN_MANAGER ": rootfs unavailable or locked by another operation: %s\n", root);
            pdn_events_system_problem("lock_failed", "Cannot lock the selected rootfs",
                "Check filesystem locking support and permissions; inspect stderr", saved);
            result = 2;
        }
        goto done;
    }
    if (config && action == 2) { result = pdn_options_clear(rootfd); goto done; }
    if ((!config && !no_config) || (config && action == 1)) {
        result = pdn_options_load(rootfd, &options);
        if (result) goto done;
    }
    if (config && action == 1) { pdn_options_show(&options); result = 0; goto done; }
    for (i = 0; i < cli.bind_count; i++) if ((result = pdn_option_add(&options, cli.bind_kind[i], cli.binds[i]))) goto done;
    for (i = 0; i < cli.env_count; i++) if ((result = pdn_option_add(&options, 'e', cli.env[i]))) goto done;
    if (cli.user && (result = pdn_option_add(&options, 'u', cli.user))) goto done;
    if (cli.workdir && (result = pdn_option_add(&options, 'w', cli.workdir))) goto done;
    if (options.user && (result = pdn_identity(rootfd, options.user, &identity))) goto done;
    if (config) { result = pdn_options_save(rootfd, &options); goto done; }
    for (i = 0; i < options.bind_count; i++) {
        char *binding = NULL;
        result = parse_bind(options.binds[i], &binding);
        if (result) goto done;
        free(options.binds[i]);
        options.binds[i] = binding;
    }
#ifndef PDN_CHROOT_ONLY
    tmp = nonempty("PROOT_TMP_DIR");
    const char *temp_source = "PROOT_TMP_DIR";
    if (!tmp) { tmp = nonempty("TMPDIR"); temp_source = "TMPDIR"; }
    if (!tmp) temp_source = "rootfs/.pdn-tmp";
    temp = tmp ? realpath(tmp, NULL) : join(root, ".pdn-tmp");
    if (!temp) { result = temp_error(tmp, temp_source, errno); goto done; }
    if (!tmp && mkdir(temp, 0700) < 0 && errno != EEXIST) {
        result = temp_error(temp, temp_source, errno); goto done;
    }
    struct stat temp_stat;
    if (lstat(temp, &temp_stat) < 0) { result = temp_error(temp, temp_source, errno); goto done; }
    if (!S_ISDIR(temp_stat.st_mode)) { result = temp_error(temp, temp_source, ENOTDIR); goto done; }
    if (access(temp, W_OK | X_OK) < 0) { result = temp_error(temp, temp_source, errno); goto done; }
    setenv("PROOT_TMP_DIR", temp, 1);
    unsetenv("LD_PRELOAD");
    unsetenv("LD_LIBRARY_PATH");
    unsetenv("ENV");
    unsetenv("BASH_ENV");
    setenv("HOME", identity.home ? identity.home : "/root", 1);
    setenv("USER", identity.name ? identity.name : "root", 1);
    setenv("LOGNAME", identity.name ? identity.name : "root", 1);
    setenv("SHELL", identity.shell ? identity.shell : "/bin/sh", 1);
    setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
    setenv("TMPDIR", "/tmp", 1);
    args = calloc((size_t)argc + (size_t)options.bind_count * 2 + (size_t)options.env_count + 48, sizeof(*args));
    if (!args) { result = coded_fail("out_of_memory", "out of memory", argv[1]); goto done; }
    args[n++] = argv[0];
    args[n++] = "-0";
    if (options.user && strcmp(identity.ids, "0:0")) { args[n++] = "-i"; args[n++] = identity.ids; }
    args[n++] = "--link2symlink";
    args[n++] = "-L";
    args[n++] = "--kernel-release=6.17.0-pr";
    args[n++] = "--kill-on-exit";
    args[n++] = "-r"; args[n++] = root;
    args[n++] = "-b"; args[n++] = "/dev";
    args[n++] = "-b"; args[n++] = "/proc";
    args[n++] = "-b"; args[n++] = "/sys";
    for (i = 0; i < options.bind_count; i++) {
        args[n++] = "-b"; args[n++] = options.binds[i];
    }
    args[n++] = "-w"; args[n++] = "/";
    args[n++] = "/bin/sh";
    args[n++] = "-c";
    args[n++] = "while [ \"$1\" != -- ]; do export \"$1\" || exit 2; shift; done; shift; "
                "if [ -n \"$1\" ]; then cd \"$1\" || exit 2; fi; "
                "if [ \"$3\" = command ]; then shift 4; exec \"$@\"; fi; "
                "if [ -z \"$1\" ]; then cd \"$HOME\" 2>/dev/null || cd / || exit 2; fi; "
                "if [ -n \"$2\" ]; then exec \"$2\" -l; fi; "
                "if [ -x /bin/bash ]; then "
                "if [ \"$4\" = default ]; then SHELL=/bin/bash; export SHELL; fi; exec /bin/bash -l; fi; "
                "exec /bin/sh -l";
    args[n++] = "pdn";
    for (i = 0; i < options.env_count; i++) {
        if (!strncmp(options.env[i], "SHELL=", 6)) shell_override = 1;
        args[n++] = options.env[i];
    }
    args[n++] = "--";
    args[n++] = options.workdir ? options.workdir : "";
    args[n++] = identity.shell ? identity.shell : "";
    args[n++] = command < argc ? "command" : "interactive";
    args[n++] = shell_override ? "override" : "default";
    pdn_events_login_shell(command >= argc);
    for (; command < argc; command++) args[n++] = argv[command];
    pdn_events_stage("starting");
    pdn_auto_accel = 1;
    result = proot_main(n, args);
    pdn_auto_accel = 0;
#else
    result = pdn_chroot(root, rootfd, &options, &identity, argv + command);
#endif
done:
#ifndef PDN_CHROOT_ONLY
    pdn_exec_rule_count = 0;
#endif
    if (rootfd >= 0) close(rootfd);
    pdn_options_free(&options);
    pdn_options_free(&cli);
    pdn_identity_free(&identity);
    free(args); free(root); free(temp);
    return result;
}


static int list(int json)
{
    char *base = pdn_rootfs_base(), *buffer = NULL;
    struct dirent **entries;
    int count, emitted = 0, result = 0;
    size_t size = 0;
    FILE *output = stdout;
    if (!base) return coded_fail(nonempty(PDN_ROOTFS_ENV) || nonempty("HOME") ? "out_of_memory" : "invalid_argument", "set " PDN_ROOTFS_ENV " or HOME", "list");
    count = scandir(base, &entries, NULL, alphasort);
    if (count < 0) {
        int saved = errno;
        free(base);
        if (saved == ENOENT) { puts(json ? "{\"version\":1,\"distributions\":[]}" : "No local rootfs found."); return 0; }
        return root_error(strerror(saved), "rootfs directory", saved);
    }
    if (json) {
        output = open_memstream(&buffer, &size);
        if (!output) { result = coded_fail("out_of_memory", "cannot allocate instance listing", "list"); goto done; }
        fputs("{\"version\":1,\"distributions\":[", output);
    }
    for (int i = 0; i < count; i++) {
        char *path = join(base, entries[i]->d_name);
        if (valid_name(entries[i]->d_name) && directory(path)) {
            if (json) {
                struct pdn_instance instance;
                int rootfd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
                if (rootfd < 0) { result = root_error(strerror(errno), path, errno); free(path); break; }
                int status = pdn_instance_read(rootfd, &instance), saved = errno;
                close(rootfd);
                if (status < 0 || (status > 0 && strcmp(instance.name, entries[i]->d_name))) {
                    fprintf(stderr, PDN_MANAGER ": invalid instance metadata for %s: %s\n", entries[i]->d_name, strerror(status < 0 ? saved : EINVAL));
                    pdn_events_system_problem("instance_metadata_invalid", "Cannot read valid instance metadata", "Inspect .pdn-instance or restore a valid backup; plain list and explicit rootfs execution remain available", status < 0 ? saved : EINVAL);
                    result = 2; free(path); break;
                }
                if (emitted++) fputc(',', output);
                fputs("{\"name\":", output);
                pdn_json_string(output, entries[i]->d_name);
                fputs(",\"rootfs\":", output);
                pdn_json_string(output, path);
                fputs(",\"instance\":", output);
                if (status) pdn_instance_json(output, &instance);
                else fputs("null", output);
                fputc('}', output);
            } else puts(entries[i]->d_name);
        }
        free(path);
    }
    if (json) {
        fputs("]}\n", output);
        if (ferror(output)) result = coded_fail("file_io_failed", "cannot prepare instance listing", "list");
        if (fclose(output) != 0 && !result) result = coded_fail("file_io_failed", "cannot finish instance listing", "list");
        output = NULL;
        if (!result && fwrite(buffer, 1, size, stdout) != size) result = coded_fail("file_io_failed", "cannot write instance listing", "list");
    }
done:
    for (int i = 0; i < count; i++) free(entries[i]);
    free(entries); free(base); free(buffer);
    return result;
}

static int dispatch(int argc, char *const argv[])
{
#ifndef PDN_CHROOT_ONLY
    const char *name = strrchr(argv[0], '/');
    int named_pdn = equal(name ? name + 1 : argv[0], "pdn");
#else
    int named_pdn = 1;
#endif
    if (argc > 1) {
#ifdef PDN_WITH_INSTALL
        for (int i = 2; i < argc && !equal(argv[i], "--"); i++) {
#ifdef PDN_CHROOT_ONLY
            if (equal(argv[i], "--danger") && !equal(argv[1], "login") && !equal(argv[1], "exec"))
                return fail("invalid option", argv[i]);
#endif
            if (!equal(argv[i], "--from-pdn")) continue;
#ifdef PDN_CHROOT_ONLY
            if (i == 4 && argc == 5 && equal(argv[1], "restore")) {
                REQUIRE_ROOT();
                return pdn_archive(argv[2], argv[3], 1, 1);
            }
#endif
            return fail("invalid option", argv[i]);
        }
        if (equal(argv[1], "backup") || equal(argv[1], "restore")) {
            if (argc == 3 && (equal(argv[2], "--help") || equal(argv[2], "-h"))) return help();
            if (argc != 4) return fail("usage", "backup|restore NAME FILE.tar.gz");
            REQUIRE_ROOT();
            return pdn_archive(argv[2], argv[3], equal(argv[1], "restore"), 0);
        }
        if (equal(argv[1], "recovery")) {
            if (argc < 3 || (!equal(argv[2], "list") && !equal(argv[2], "clear")))
                return fail("usage", "recovery list [--json] | recovery clear [ID] --yes");
            int clearing = equal(argv[2], "clear"), json = 0, yes = 0;
            const char *id = NULL;
            for (int i = 3; i < argc; i++) {
                if (equal(argv[i], "--json") && !clearing && !json) json = 1;
                else if ((equal(argv[i], "--yes") || equal(argv[i], "-y")) && clearing && !yes) yes = 1;
                else if (clearing && argv[i][0] != '-' && !id) id = argv[i];
                else return fail("unexpected argument", argv[i]);
            }
            if (clearing && !yes) return fail("confirmation required", "recovery clear [ID] --yes");
            REQUIRE_ROOT();
            return pdn_recovery(id, clearing, json);
        }
        if (equal(argv[1], "cache")) {
            if (argc == 3 && (equal(argv[2], "--help") || equal(argv[2], "-h"))) return help();
            if (argc < 3 || (!equal(argv[2], "list") && !equal(argv[2], "clear")))
                return fail("usage", "cache list [DISTRO] [--json] | cache clear [DISTRO] --yes");
            int clearing = equal(argv[2], "clear"), json = 0, yes = 0;
            const char *distro = NULL;
            for (int i = 3; i < argc; i++) {
                if (equal(argv[i], "--json") && !clearing && !json) json = 1;
                else if ((equal(argv[i], "--yes") || equal(argv[i], "-y")) && clearing && !yes) yes = 1;
                else if (argv[i][0] != '-' && !distro) distro = argv[i];
                else return fail("unexpected argument", argv[i]);
            }
            if (clearing && !yes) return fail("confirmation required", "cache clear [DISTRO] --yes");
            REQUIRE_ROOT();
            return pdn_cache(distro, clearing, json, yes);
        }
        if (equal(argv[1], "mirrors")) {
            int json = 0;
            const char *distro = NULL;
            for (int i = 2; i < argc; i++) {
                if (equal(argv[i], "--json") && !json) json = 1;
                else if (argv[i][0] != '-' && !distro) distro = argv[i];
                else return fail("unexpected argument", argv[i]);
            }
            return json ? pdn_mirrors_json(distro) : pdn_mirrors(distro);
        }
        if (equal(argv[1], "clone") || equal(argv[1], "rename")) {
            if (argc == 3 && (equal(argv[2], "--help") || equal(argv[2], "-h"))) return help();
            if (argc != 4) return fail("usage", "clone SOURCE TARGET | rename SOURCE TARGET");
            REQUIRE_ROOT();
            return equal(argv[1], "clone") ? pdn_clone(argv[2], argv[3]) : pdn_rename(argv[2], argv[3]);
        }
        if (equal(argv[1], "install")) {
            if (argc == 3 && (equal(argv[2], "--help") || equal(argv[2], "-h"))) return help();
            if (argc < 3) return fail("missing distro", "run list --available");
            int custom = equal(argv[2], "custom"), oci = equal(argv[2], "oci");
            const char *alias = NULL, *archive = NULL, *mirror = NULL, *url = NULL, *sha256 = NULL, *image = NULL;
            for (int i = 3; i < argc; i += 2) {
                const char *option = argv[i];
                if (oci && (equal(option, "--url") || equal(option, "--sha256")))
                    return fail("oci uses internal manifest/blob digests and does not support", option);
                if (!oci && equal(option, "--image")) return fail("only install oci supports", option);
                if (i + 1 >= argc) return fail("missing option value", option);
                if (equal(option, (custom || oci) ? "--as" : "--name") && !alias) alias = argv[i + 1];
                else if (equal(option, "--image") && !image) image = argv[i + 1];
                else if (equal(option, "--archive") && !archive) archive = argv[i + 1];
                else if (equal(option, "--mirror") && custom) return fail("custom does not support --mirror", option);
                else if (equal(option, "--mirror") && !mirror) mirror = argv[i + 1];
                else if (!custom && (equal(option, "--url") || equal(option, "--sha256")))
                    return fail("option requires install custom", option);
                else if (equal(option, "--url") && !url) url = argv[i + 1];
                else if (equal(option, "--sha256") && !sha256) sha256 = argv[i + 1];
                else return fail("unexpected or duplicate install option", option);
            }
            if (archive && mirror) return fail("unexpected or duplicate install option", "--mirror and --archive");
            if (oci && !alias) return fail("oci requires --as NAME", "missing instance name");
            if (oci && !!archive == !!image) return fail("oci requires exactly one of --archive or --image", "invalid source");
            if (custom && !alias) return fail("custom requires --as NAME", "missing instance name");
            if (custom && !!archive == !!url) return fail("custom requires exactly one of --archive or --url", "invalid source");
            if (archive && !*archive) return fail("empty archive path", "--archive");
            if (url) {
                const char *host = !strncmp(url, "https://", 8) ? url + 8 :
                                   !strncmp(url, "http://", 7) ? url + 7 : NULL;
                if (!host || !strcspn(host, "/?#"))
                    return fail("expected http:// or https:// URL with a host", "--url");
                for (const unsigned char *c = (const unsigned char *)url; *c; c++)
                    if (*c <= 32 || *c == 127) return fail("space or control character in URL", "--url");
            }
            if (sha256 && (strlen(sha256) != 64 || strspn(sha256, "0123456789abcdefABCDEF") != 64))
                return fail("expected exactly 64 hexadecimal characters", "--sha256");
            REQUIRE_ROOT();
            return pdn_install_as(argv[2], archive, mirror, alias, url, sha256, image);
        }
#endif
        if (equal(argv[1], "login") || equal(argv[1], "exec") || equal(argv[1], "config")) return pdn_login(argc, argv);
        if (equal(argv[1], "uninstall") || equal(argv[1], "remove")) {
            if (argc == 3 && (equal(argv[2], "--help") || equal(argv[2], "-h"))) return help();
            if (argc < 3 || argc > 4 || (argc == 4 && !equal(argv[3], "--yes") && !equal(argv[3], "-y")))
                return fail("usage", "uninstall NAME [--yes | -y]");
            if (!valid_name(argv[2])) return fail("invalid name", argv[2]);
            REQUIRE_ROOT();
            return pdn_remove(argv[2], argc == 4);
        }
        if (equal(argv[1], "list") || equal(argv[1], "ls")) {
            int json = 0, available = 0;
            for (int i = 2; i < argc; i++) {
                if (equal(argv[i], "--json") && !json) json = 1;
#ifdef PDN_WITH_INSTALL
                else if (equal(argv[i], "--available") && !available) available = 1;
#endif
                else return fail("unexpected argument", argv[i]);
            }
#ifdef PDN_WITH_INSTALL
            if (available) return json ? pdn_available_json() : pdn_available();
#else
            (void)available;
#endif
            REQUIRE_ROOT();
            return list(json);
        }
        if (equal(argv[1], "help")) return help();
#ifndef PDN_CHROOT_ONLY
        if (equal(argv[1], "version")) {
            char *version_args[] = {argv[0], "--version", NULL};
            return proot_main(2, version_args);
        }
        if (equal(argv[1], "proot")) return proot_main(argc - 1, argv + 1);
#else
        if (equal(argv[1], "version") || equal(argv[1], "--version") || equal(argv[1], "-V")) {
            puts("chroot-distro-nolib " PDN_VERSION);
            return 0;
        }
#endif
        if (named_pdn && (equal(argv[1], "--help") || equal(argv[1], "-h"))) return help();
        if (named_pdn && argv[1][0] != '-') return fail("unknown command", argv[1]);
    } else if (named_pdn) return help();
#ifndef PDN_CHROOT_ONLY
    return proot_main(argc, argv);
#else
    return fail("unknown option", argv[1]);
#endif
}

int main(int argc, char *const argv[])
{
    const char *operation = "proot";
    const char *names[] = {"install", "login", "exec", "config", "backup", "restore", "clone", "rename", "cache", "recovery", "mirrors", "list", "remove", "help", "version"};
    if (argc > 1) {
        operation = argv[1][0] == '-' ? "proot" : "unknown";
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) if (equal(argv[1], names[i])) operation = names[i];
        if (equal(argv[1], "--version") || equal(argv[1], "-V")) operation = "version";
        if (equal(argv[1], "--help") || equal(argv[1], "-h")) operation = "help";
        if (equal(argv[1], "ls")) operation = "list";
        if (equal(argv[1], "uninstall")) operation = "remove";
    }
#ifdef PDN_CHROOT_ONLY
    /* Validate locally before opening the event channel. Only the final
     * process may write the started record. */
    const char *failure = NULL;
    int result = 0;
    if (geteuid() != 0 && !equal(operation, "version") && !equal(operation, "help") &&
        !equal(operation, "mirrors") && !equal(operation, "unknown") && !equal(operation, "proot")) {
        checking = 1;
        result = dispatch(argc, argv);
        if (result == NEED_ROOT) failure = elevate(argc, argv);
    }
#endif
    int status = pdn_events_begin(operation);
    if (status) return status;
    pdn_events_stage("preparing");
#ifdef PDN_CHROOT_ONLY
    if (failure) {
        fprintf(stderr, "chdn: root required: %s. Use su -c 'chdn ...'\n", failure);
        pdn_events_problem("root_required", failure, "Use su -c 'chdn ...'");
        status = 2;
    } else if (checking) {
        status = result;
        if (status) pdn_events_problem("invalid_argument", "Invalid arguments", "See chdn help");
    } else
#endif
        status = dispatch(argc, argv);
    pdn_events_finish(status);
    return status;
}
