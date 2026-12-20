#include <archive.h>
#include <archive_entry.h>
#include <curl/curl.h>
#include <mbedtls/md.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define PDN_VERSION_ONLY
#include "proot.h"
#undef PDN_VERSION_ONLY

#include "pdn_dir.h"
#include "pdn_distros.h"
#include "pdn_events.h"
#include "pdn_json.h"
#include "pdn_instance.h"
#include "pdn_oci.h"
#include "pdn_recovery.h"
#include <sys/wait.h>

static volatile sig_atomic_t cancelled;

static void cancel_install(int signal_number)
{
    cancelled = signal_number;
}

static int error(const char *message)
{
    if (!pdn_events_has_error()) pdn_events_error(message);
    fprintf(stderr, "pdn: %s\n", message);
    return -1;
}

static int problem(const char *code, const char *message)
{
    const char *advice = "Check the selected archive and destination, then retry";
    if (!strcmp(code, "resolution_failed") || !strcmp(code, "connection_failed") ||
        !strcmp(code, "download_timeout") || !strcmp(code, "http_error") || !strcmp(code, "download_failed"))
        advice = "Check network access or choose another mirror with pdn mirrors";
    else if (!strcmp(code, "tls_failed")) advice = "Check the trusted CA bundle and system clock, or choose another HTTPS mirror";
    else if (!strcmp(code, "distro_unknown")) advice = "Run pdn list --available and select a supported distro";
    else if (!strcmp(code, "mirror_invalid")) advice = "Run pdn mirrors and select a listed mirror";
    else if (!strcmp(code, "operation_busy")) advice = "Wait for the current operation to finish, then retry";
    else if (!strcmp(code, "lock_failed")) advice = "Check rootfs locking support and permissions, then retry";
    else if (!strcmp(code, "rootfs_exists")) advice = "Preserve the existing rootfs or select a fresh rootfs directory";
    else if (!strcmp(code, "archive_size_mismatch") || !strcmp(code, "archive_checksum_mismatch"))
        advice = "Check the archive against the expected size and SHA256";
    else if (!strcmp(code, "archive_limit_exceeded")) advice = "Select an archive within the configured extraction limits";
    else if (!strcmp(code, "keyring_initialization_failed")) advice = "Check the package keyring initialization output and retry installation";
    pdn_events_problem(code, message, advice);
    return error(message);
}

static int system_error(const char *code, const char *message, int saved_errno)
{
    pdn_events_system_problem(code, message, "Check the reported cause and retry", saved_errno);
    return error(message);
}

static int archive_problem(struct archive *archive, int writing)
{
    const char *message = archive_error_string(archive);
    int code = archive_errno(archive);
    if (!message) message = writing ? "cannot write extracted data" : "corrupt archive";
    if (writing && (!strncmp(message, "Cannot extract through symlink ", 31) ||
                    !strcmp(message, "Path contains '..'") || !strcmp(message, "Path is absolute")))
        return problem("archive_unsafe", message);
    return system_error(writing ? "extraction_failed" : "archive_corrupt", message, code);
}

static int rootfs_error(const char *action, const char *path, int code)
{
    const char *configured = getenv(PDN_ROOTFS_ENV);
    const char *kind = code == EACCES || code == EPERM ? "directory_permission" :
                       code == EROFS ? "directory_read_only" :
                       code == ENOTDIR ? "directory_not_directory" :
                       code == ENOENT ? "directory_missing" :
                       code == ENOSPC || code == EDQUOT ? "storage_full" :
                       code == ENOMEM ? "out_of_memory" : "directory_unavailable";
    pdn_events_problem(kind, "Cannot access rootfs directory",
                       !strcmp(kind, "storage_full") ? "Free storage or quota in the selected rootfs location, then retry" :
                       !strcmp(kind, "out_of_memory") ? "Free memory and retry" :
                       "Set " PDN_ROOTFS_ENV " to a writable directory");
    fprintf(stderr, "pdn: cannot %s rootfs directory '%s': %s (errno=%d)\n",
            action, path, strerror(code), code);
    fprintf(stderr, PDN_MANAGER ": rootfs location selected by %s; set " PDN_ROOTFS_ENV " to a writable directory.\n",
            configured && *configured ? PDN_ROOTFS_ENV : "$HOME/" PDN_ROOTFS_DEFAULT);
    return -1;
}

static int mkdirs(char *path)
{
    char *p;
    for (p = path + 1; ; p++) {
        char saved = *p;
        if (saved == '/' || saved == '\0') {
            *p = '\0';
            if (mkdir(path, 0700) < 0 && errno != EEXIST) { *p = saved; return -1; }
            *p = saved;
        }
        if (!saved) break;
    }
    return 0;
}

static int remove_entry(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
    (void)st; (void)type; (void)ftw;
    return remove(path);
}

static int exists_distro(const char *name)
{
    DIR *dir = opendir(".");
    struct dirent *entry;
    int found = 0;
    if (!dir) return system_error("file_io_failed", "cannot inspect installed rootfs names", errno);
    for (;;) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) { if (errno) found = system_error("file_io_failed", "cannot inspect installed rootfs names", errno); break; }
        if (!strcasecmp(entry->d_name, name)) { found = 1; break; }
    }
    closedir(dir);
    return found;
}

#define CUSTOM_LIMIT (INT64_C(4) * 1024 * 1024 * 1024)

static int is_generic(const struct distro *distro)
{
    return !strcmp(distro->name, "custom") || !strcmp(distro->name, "oci");
}

struct transfer {
    FILE *file;
    size_t size;
    size_t offset;
    int percent;
    int write_errno;
    int write_failed;
    int too_large;
    int retry;
    int invalid;
    int ready;
    int range_seen;
    int encoding_seen;
    long response;
    const struct distro *distro;
};

static int verify(const struct distro *distro, const char *path);

static int range_number(const char **value, unsigned long long *number)
{
    char *end;
    if (**value < '0' || **value > '9') return -1;
    errno = 0;
    *number = strtoull(*value, &end, 10);
    if (errno == ERANGE) return -1;
    *value = end;
    return 0;
}

static size_t receive_header(void *data, size_t size, size_t count, void *context)
{
    struct transfer *transfer = context;
    size_t bytes = size * count;
    char line[1024];
    if (bytes >= sizeof(line)) {
        if (transfer->response != 200 && transfer->response != 206 && strncmp(data, "HTTP/", 5))
            return bytes;
        if (strncasecmp(data, "Content-Range:", 14) && strncasecmp(data, "Content-Encoding:", 17) &&
            strncmp(data, "HTTP/", 5)) return bytes;
        transfer->invalid = 1;
        transfer->retry = transfer->offset != 0;
        return 0;
    }
    memcpy(line, data, bytes);
    line[bytes] = '\0';
    if (!strncmp(line, "HTTP/", 5)) {
        char *space = strchr(line, ' ');
        transfer->response = space ? strtol(space + 1, NULL, 10) : 0;
        transfer->range_seen = 0;
        transfer->encoding_seen = 0;
        transfer->invalid = 0;
        transfer->ready = 0;
        transfer->retry = 0;
    } else if (transfer->response != 200 && transfer->response != 206 &&
               strcmp(line, "\r\n") && strcmp(line, "\n")) {
        return bytes;
    } else if (!strncasecmp(line, "Content-Range:", 14)) {
        unsigned long long first, last, total;
        const char *value = line + 14;
        while (*value == ' ' || *value == '\t') value++;
        if (transfer->range_seen++ ||
            strncmp(value, "bytes ", 6) ||
            (value += 6, range_number(&value, &first)) || *value++ != '-' ||
            range_number(&value, &last) || *value++ != '/' || range_number(&value, &total) ||
            strspn(value, " \t\r\n") != strlen(value) ||
            first != transfer->offset || last != transfer->distro->size - 1 ||
            total != transfer->distro->size || first > last)
            transfer->invalid = 1;
    } else if (!strncasecmp(line, "Content-Encoding:", 17)) {
        char *value = line + 17;
        while (*value == ' ' || *value == '\t') value++;
        size_t length = strcspn(value, "\r\n");
        while (length && (value[length - 1] == ' ' || value[length - 1] == '\t')) length--;
        if (transfer->encoding_seen++ || length != 8 || strncasecmp(value, "identity", 8))
            transfer->invalid = 1;
    } else if (!strcmp(line, "\r\n") || !strcmp(line, "\n")) {
        if (transfer->response >= 100 && transfer->response < 200) return bytes;
        if (transfer->response >= 300 && transfer->response < 400) return bytes;
        if (transfer->response >= 400 && transfer->response != 416) return bytes;
        if (transfer->offset && (transfer->response == 200 || transfer->response == 416 ||
            (transfer->response == 206 && (transfer->invalid || transfer->range_seen != 1)))) {
            transfer->retry = 1;
            return 0;
        }
        if (transfer->invalid || (!transfer->offset && transfer->response == 206) ||
            (!transfer->offset && transfer->range_seen)) {
            transfer->invalid = 1;
            return 0;
        }
        transfer->ready = transfer->offset ? transfer->response == 206 : transfer->response == 200;
    }
    return bytes;
}

static size_t receive(void *data, size_t size, size_t count, void *context)
{
    struct transfer *transfer = context;
    size_t bytes = size * count;
    if (cancelled) return 0;
    if (!transfer->ready) {
        if (transfer->response >= 300 && transfer->response < 400) return bytes;
        return 0;
    }
    if (bytes > transfer->distro->size - transfer->size) { transfer->too_large = 1; return 0; }
    size_t requested = bytes;
    errno = 0;
    bytes = fwrite(data, 1, bytes, transfer->file);
    if (bytes != requested) { transfer->write_errno = errno; transfer->write_failed = 1; }
    transfer->size += bytes;
    return bytes;
}

static int progress(void *context, curl_off_t total, curl_off_t current,
                    curl_off_t upload_total, curl_off_t uploaded)
{
    struct transfer *transfer = context;
    if (is_generic(transfer->distro)) {
        pdn_events_progress((long long)transfer->size, total > 0 ? (long long)total : -1);
        return cancelled != 0;
    }
    curl_off_t complete = (curl_off_t)transfer->offset + current;
    if (complete > (curl_off_t)transfer->distro->size) complete = (curl_off_t)transfer->distro->size;
    int percent = transfer->distro->size ? (int)(complete * 100 / transfer->distro->size) : 0;
    (void)total; (void)upload_total; (void)uploaded;
    pdn_events_progress((long long)complete, (long long)transfer->distro->size);
    if (percent / 10 > transfer->percent / 10) {
        fprintf(stderr, "Downloading %s: %d%%\n", transfer->distro->name, percent);
        transfer->percent = percent;
    }
    return cancelled != 0;
}

static int download(const struct distro *distro, const char *url, const char *path)
{
    struct stat st;
    int custom = is_generic(distro);
    int fd = open(path, O_RDWR | O_CREAT | (custom ? O_EXCL : 0) | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0) return system_error("file_io_failed", "cannot open download cache", errno) - 1;
    if (fstat(fd, &st) < 0) {
        int saved = errno; close(fd);
        return system_error("file_io_failed", "cannot inspect download cache", saved) - 1;
    }
    if (!S_ISREG(st.st_mode) || st.st_nlink != 1) {
        close(fd); return problem("file_io_failed", "download cache must be a private regular file") - 1;
    }
    if (st.st_size < 0 || (uintmax_t)st.st_size > distro->size) {
        if (ftruncate(fd, 0) < 0) {
            int saved = errno; close(fd); return system_error("file_io_failed", "cannot clear oversized download", saved) - 1;
        }
        st.st_size = 0;
    }
    if ((size_t)st.st_size == distro->size) {
        close(fd);
        int result = verify(distro, path);
        if (!result || cancelled || result == -2) return result;
        if (unlink(path) < 0) return system_error("file_io_failed", "cannot remove corrupt download", errno) - 1;
        pdn_events_clear_error();
        return download(distro, url, path);
    }
    FILE *file = fdopen(fd, "r+b");
    if (!file) { int saved = errno; close(fd); return system_error("file_io_failed", "cannot open download cache", saved) - 1; }
    const char *ca = getenv("PDN_CA_BUNDLE");
    for (int attempt = 0; attempt < 2; attempt++) {
        CURL *curl;
        CURLcode status;
        struct transfer transfer = {.distro = distro, .file = file, .size = (size_t)st.st_size,
                                    .offset = (size_t)st.st_size};
        char details[CURL_ERROR_SIZE] = {0};
        pdn_events_stage("downloading");
        pdn_events_progress((long long)transfer.offset, custom ? -1 : (long long)distro->size);
        if (fseeko(file, st.st_size, SEEK_SET) != 0) {
            int saved = errno; fclose(file); return system_error("file_io_failed", "cannot seek download cache", saved) - 1;
        }
        curl = curl_easy_init();
        if (!curl) { fclose(file); return problem("download_failed", "cannot initialize HTTPS"); }
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "proot-distro-nolib/" PDN_VERSION);
        const char *protocols = custom ? "http,https" : "https";
        if (curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, protocols) != CURLE_OK ||
            curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, protocols) != CURLE_OK) {
            curl_easy_cleanup(curl);
            fclose(file);
            return problem("download_failed", "cannot restrict download protocols");
        }
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
        curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, distro->timeout);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
        curl_easy_setopt(curl, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)distro->size);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(curl, CURLOPT_HTTP_CONTENT_DECODING, 0L);
        if (transfer.offset) curl_easy_setopt(curl, CURLOPT_RESUME_FROM_LARGE, (curl_off_t)transfer.offset);
        if (ca && *ca) curl_easy_setopt(curl, CURLOPT_CAINFO, ca);
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, details);
        curl_easy_setopt(curl, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, receive_header);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &transfer);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
        status = curl_easy_perform(curl);
        curl_easy_cleanup(curl);
        if (fflush(file) != 0) {
            transfer.write_errno = errno;
            transfer.write_failed = 1;
            if (status == CURLE_OK) status = CURLE_WRITE_ERROR;
        }
        if (transfer.retry && !attempt && !cancelled && !transfer.write_failed) {
            if (ftruncate(fileno(file), 0) < 0) {
                int saved = errno; fclose(file); return system_error("file_io_failed", "cannot restart download cache", saved) - 1;
            }
            clearerr(file);
            st.st_size = 0;
            continue;
        }
        if (fclose(file) != 0) {
            transfer.write_errno = errno;
            transfer.write_failed = 1;
            if (status == CURLE_OK) status = CURLE_WRITE_ERROR;
        }
        if (transfer.write_failed)
            return system_error("file_io_failed", "cannot write or close download cache", transfer.write_errno) - 1;
        if (transfer.too_large || transfer.invalid || status == CURLE_FILESIZE_EXCEEDED ||
            (status == CURLE_OK && (custom ? !transfer.ready : transfer.size != distro->size))) {
            if (unlink(path) < 0 && errno != ENOENT)
                return system_error("file_io_failed", "cannot remove invalid download", errno) - 1;
            return problem("archive_size_mismatch", "invalid archive response or size");
        }
        if (status != CURLE_OK) {
            const char *message = *details ? details : curl_easy_strerror(status);
            const char *code = status == CURLE_COULDNT_RESOLVE_HOST || status == CURLE_COULDNT_RESOLVE_PROXY ? "resolution_failed" :
                status == CURLE_COULDNT_CONNECT ? "connection_failed" :
                status == CURLE_OPERATION_TIMEDOUT ? "download_timeout" :
                status == CURLE_SSL_CONNECT_ERROR || status == CURLE_PEER_FAILED_VERIFICATION ||
                status == CURLE_SSL_CERTPROBLEM || status == CURLE_SSL_CIPHER ||
                status == CURLE_SSL_CACERT_BADFILE || status == CURLE_SSL_ISSUER_ERROR ? "tls_failed" :
                status == CURLE_HTTP_RETURNED_ERROR ? "http_error" : "download_failed";
            return problem(code, message);
        }
        pdn_events_progress((long long)transfer.size, (long long)(custom ? transfer.size : distro->size));
        return 0;
    }
    fclose(file);
    return problem("download_failed", "cannot restart download");
}

static int copy_archive_at(const struct distro *distro, const char *source, int directory, const char *destination)
{
    int stream = !strcmp(source, "-");
    int fd = stream ? dup(STDIN_FILENO) : open(source, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    struct stat st;
    FILE *input, *output;
    if (fd < 0) return system_error("file_io_failed", "cannot open local archive", errno);
    if (fstat(fd, &st) < 0) {
        int saved = errno; close(fd); return system_error("file_io_failed", "cannot inspect local archive", saved);
    }
    if (!S_ISREG(st.st_mode) && !(stream && (S_ISFIFO(st.st_mode) || S_ISSOCK(st.st_mode)))) { close(fd); return problem("file_io_failed", "archive must be a regular file or input stream"); }
    input = fdopen(fd, "rb");
    if (!input) { int saved = errno; close(fd); return system_error("file_io_failed", "cannot open local archive", saved); }
    char buffer[65536];
    size_t size, total = 0;
    int result = 0;
    const char *message = "cannot copy local archive or archive is too large";
    fd = openat(directory, destination, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) { int saved = errno; fclose(input); return system_error("file_io_failed", "cannot stage local archive", saved); }
    output = fdopen(fd, "wb");
    if (!output) { int saved = errno; close(fd); fclose(input); return system_error("file_io_failed", "cannot stage local archive", saved); }
    for (;;) {
        if (cancelled) { result = -1; break; }
        errno = 0;
        size = fread(buffer, 1, sizeof(buffer), input);
        int saved = errno;
        if (ferror(input)) { system_error("file_io_failed", message, saved); result = -1; break; }
        if (!size) break;
        if (cancelled) { result = -1; break; }
        if ((total += size) > distro->size) { problem("archive_size_mismatch", message); result = -1; break; }
        errno = 0;
        if (fwrite(buffer, 1, size, output) != size) { system_error("file_io_failed", message, errno); result = -1; break; }
    }
    fclose(input);
    if (fclose(output) != 0) { if (!result) system_error("file_io_failed", message, errno); result = -1; }
    if (result && !pdn_events_has_error()) return error(message);
    return result;
}

static int copy_archive(const struct distro *distro, const char *source, const char *destination)
{
    return copy_archive_at(distro, source, AT_FDCWD, destination);
}

static int verify_file(const char *path, const char *expected, off_t limit, int exact, char hex[65])
{
    unsigned char digest[32], buffer[65536];
    struct stat st;
    mbedtls_md_context_t context;
    size_t i;
    ssize_t length;
    int status = 0;
    pdn_events_stage("verifying");
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return system_error("file_io_failed", "cannot open archive for verification", errno) - 1;
    if (fstat(fd, &st) < 0) {
        int saved = errno; close(fd); return system_error("file_io_failed", "incorrect archive size", saved) - 1;
    }
    if (!S_ISREG(st.st_mode) || (exact ? st.st_size != limit : st.st_size > limit)) {
        close(fd); return problem("archive_size_mismatch", "incorrect archive size");
    }
    mbedtls_md_init(&context);
    status = mbedtls_md_setup(&context, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0);
    if (!status) status = mbedtls_md_starts(&context);
    while (!status && !cancelled) {
        length = read(fd, buffer, sizeof(buffer));
        if (length < 0 && errno == EINTR) continue;
        if (length < 0) {
            int saved = errno; mbedtls_md_free(&context); close(fd);
            return system_error("file_io_failed", "cannot read archive for verification", saved) - 1;
        }
        if (!length) break;
        status = mbedtls_md_update(&context, buffer, (size_t)length);
    }
    if (!status) status = mbedtls_md_finish(&context, digest);
    mbedtls_md_free(&context);
    close(fd);
    if (cancelled) return -1;
    if (status) return problem("archive_hash_failed", "cannot hash archive");
    for (i = 0; i < sizeof(digest); i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (expected && strcasecmp(hex, expected) != 0) return problem("archive_checksum_mismatch", "SHA256 mismatch; archive rejected");
    return 0;
}

static int verify_archive(const struct distro *distro, const char *path, char hex[65])
{
    return verify_file(path, distro->sha256, distro->size, !is_generic(distro), hex);
}

int pdn_verify_blob(const char *path, const char *expected)
{
    char digest[65];
    return verify_file(path, expected, CUSTOM_LIMIT, 0, digest);
}

static int verify(const struct distro *distro, const char *path)
{
    char hex[65];
    return verify_archive(distro, path, hex);
}

int pdn_available(void)
{
    size_t i;
    puts("Available ARM64 systems (compressed download size):");
    for (i = 0; i < sizeof(distro_names) / sizeof(distro_names[0]); i++) {
        struct distro distro;
        find_distro(distro_names[i], &distro);
        printf("%-8s %-30s %.1f MiB\n", distro.name, distro.version, distro.size / 1048576.0);
    }
    return 0;
}

int pdn_mirrors(const char *name)
{
    size_t i, j;
    struct distro distro;
    if (name && find_distro(name, &distro) < 0) return problem("distro_unknown", "unknown distro; run pdn list --available") != 0;
    for (i = 0; i < sizeof(distro_names) / sizeof(distro_names[0]); i++) {
        if (name && strcasecmp(name, distro_names[i])) continue;
        find_distro(distro_names[i], &distro);
        printf("%s ARM64 rootfs mirrors (automatic fallback order):\n", distro.name);
        for (j = 0; j < 5 && distro.mirrors[j].name; j++)
            printf("%-10s %s\n", distro.mirrors[j].name, distro.mirrors[j].base);
    }
    return 0;
}

int pdn_available_json(void)
{
    fputs("{\"version\":1,\"distributions\":[", stdout);
    for (size_t i = 0; i < sizeof(distro_names) / sizeof(distro_names[0]); i++) {
        struct distro distro;
        find_distro(distro_names[i], &distro);
        if (i) fputc(',', stdout);
        fputs("{\"name\":", stdout);
        pdn_json_string(stdout, distro.name);
        fputs(",\"version\":", stdout);
        pdn_json_string(stdout, distro.version);
        printf(",\"architecture\":\"aarch64\",\"download_size\":%zu}", distro.size);
    }
    puts("]}");
    return 0;
}

int pdn_mirrors_json(const char *name)
{
    struct distro distro;
    int emitted = 0;
    if (name && find_distro(name, &distro) < 0)
        return problem("distro_unknown", "unknown distro; run pdn list --available") != 0;
    fputs("{\"version\":1,\"mirrors\":[", stdout);
    for (size_t i = 0; i < sizeof(distro_names) / sizeof(distro_names[0]); i++) {
        if (name && strcasecmp(name, distro_names[i])) continue;
        find_distro(distro_names[i], &distro);
        for (size_t j = 0; j < 5 && distro.mirrors[j].name; j++) {
            const struct mirror *mirror = &distro.mirrors[j];
            if (emitted++) fputc(',', stdout);
            fputs("{\"distro\":", stdout);
            pdn_json_string(stdout, distro.name);
            fputs(",\"name\":", stdout);
            pdn_json_string(stdout, mirror->name);
            fputs(",\"base_url\":", stdout);
            pdn_json_string(stdout, mirror->base);
            fputs(",\"url\":", stdout);
            pdn_json_string(stdout, mirror->url);
            printf(",\"priority\":%zu,\"official\":%s}", j,
                   strcmp(mirror->name, "official") ? "false" : "true");
        }
    }
    puts("]}");
    return 0;
}

struct cache_entry {
    char id[135];
    const char *distro;
    const char *mirror;
    size_t total;
    struct stat st;
};

static int cache_name(const char *name)
{
    return strlen(name) == 134 && name[64] == '-' && !strcmp(name + 129, ".part") &&
           strspn(name, "0123456789abcdef") == 64 &&
           strspn(name + 65, "0123456789abcdef") == 64;
}

static int cache_directory_error(const char *message, int saved_errno)
{
    const char *code = saved_errno == ENOTDIR ? "directory_not_directory" :
                       saved_errno == EACCES || saved_errno == EPERM ? "directory_permission" :
                       saved_errno == EROFS ? "directory_read_only" : "directory_unavailable";
    char detail[512];
    snprintf(detail, sizeof(detail), "%s: %s (errno=%d)", message, strerror(saved_errno), saved_errno);
    pdn_events_problem(code, detail, "Check the selected rootfs and cache directory permissions and type, then retry");
    return error(detail);
}

static int cache_order(const void *left, const void *right)
{
    return strcmp(((const struct cache_entry *)left)->id, ((const struct cache_entry *)right)->id);
}

static int cache_metadata(struct cache_entry *entry)
{
    for (size_t i = 0; i < sizeof(distro_names) / sizeof(distro_names[0]); i++) {
        struct distro distro;
        find_distro(distro_names[i], &distro);
        if (strncmp(entry->id, distro.sha256, 64)) continue;
        entry->distro = distro_names[i];
        entry->total = distro.size;
        for (size_t j = 0; j < 5 && distro.mirrors[j].name; j++) {
            unsigned char digest[32];
            char hex[65];
            const char *url = distro.mirrors[j].url;
            if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                           (const unsigned char *)url, strlen(url), digest))
                return problem("archive_hash_failed", "cannot identify cached download URL");
            for (size_t k = 0; k < sizeof(digest); k++) snprintf(hex + k * 2, 3, "%02x", digest[k]);
            if (!strncmp(entry->id + 65, hex, 64)) {
                entry->mirror = distro.mirrors[j].name;
                break;
            }
        }
        break;
    }
    return 0;
}

int pdn_cache(const char *name, int clearing, int json, int yes)
{
    struct distro selected;
    struct cache_entry *entries = NULL;
    size_t count = 0, capacity = 0, scanned = 0;
    uint64_t total = 0;
    char *base = NULL, *absolute = NULL, *path = NULL;
    int basefd = -1, cachefd = -1, lock = -1, result = 2;
    DIR *directory = NULL;
    struct stat st;
    if (name && find_distro(name, &selected)) {
        problem("distro_unknown", "unknown distro; run pdn list --available");
        goto done;
    }
    if (clearing && !yes) {
        problem("confirmation_required", "cache clear requires --yes");
        goto done;
    }
    errno = 0;
    base = pdn_rootfs_base();
    if (!base || !*base) {
        problem(!base && errno == ENOMEM ? "out_of_memory" : "directory_missing", "set " PDN_ROOTFS_ENV " or HOME");
        goto done;
    }
    if (*base == '/') absolute = strdup(base);
    else {
        char *cwd = getcwd(NULL, 0);
        if (!cwd) { system_error("directory_unavailable", "cannot determine cache location", errno); goto done; }
        if (asprintf(&absolute, "%s/%s", cwd, base) < 0) absolute = NULL;
        free(cwd);
    }
    if (!absolute || asprintf(&path, "%s/.pdn-downloads", absolute) < 0) {
        path = NULL;
        system_error("out_of_memory", "cannot allocate cache location", ENOMEM);
        goto done;
    }
    basefd = open(base, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (basefd < 0) {
        if (errno == ENOENT) goto output;
        rootfs_error("open", base, errno);
        goto done;
    }
    if (fstatat(basefd, ".pdn-downloads", &st, AT_SYMLINK_NOFOLLOW) < 0) {
        if (errno == ENOENT) goto output;
        cache_directory_error("cannot inspect download cache directory", errno);
        goto done;
    }
    if (S_ISLNK(st.st_mode)) { problem("cache_unsafe", "download cache directory must not be a symbolic link"); goto done; }
    cachefd = openat(basefd, ".pdn-downloads", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (cachefd < 0) { cache_directory_error("cannot open download cache directory", errno); goto done; }
    lock = openat(basefd, ".pdn-install.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (lock < 0) {
        if (errno == ELOOP) problem("cache_unsafe", "download cache lock must not be a symbolic link");
        else system_error("lock_failed", "cannot open download cache lock", errno);
        goto done;
    }
    if (fstat(lock, &st) < 0) { system_error("lock_failed", "cannot inspect download cache lock", errno); goto done; }
    if (!S_ISREG(st.st_mode) || st.st_nlink != 1) { problem("cache_unsafe", "download cache lock must be a private regular file"); goto done; }
    if (flock(lock, (clearing ? LOCK_EX : LOCK_SH) | LOCK_NB) < 0) {
        int saved = errno;
        if (saved == EWOULDBLOCK || saved == EAGAIN) problem("operation_busy", "download cache is busy; wait for installation or cache cleanup to finish");
        else system_error("lock_failed", "cannot lock download cache", saved);
        goto done;
    }
    int scanfd = dup(cachefd);
    if (scanfd < 0) { system_error("file_io_failed", "cannot duplicate download cache directory", errno); goto done; }
    directory = fdopendir(scanfd);
    if (!directory) { int saved = errno; close(scanfd); system_error("file_io_failed", "cannot read download cache directory", saved); goto done; }
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            if (errno) { system_error("file_io_failed", "cannot read download cache directory", errno); goto done; }
            break;
        }
        if (++scanned > 100000) { problem("cache_limit_exceeded", "download cache directory has too many entries; reduce unrelated files and retry"); goto done; }
        if (!cache_name(entry->d_name) || (name && strncmp(entry->d_name, selected.sha256, 64))) continue;
        if (count == capacity) {
            size_t next = capacity ? capacity * 2 : 16;
            struct cache_entry *grown = realloc(entries, next * sizeof(*entries));
            if (!grown) { system_error("out_of_memory", "cannot allocate download cache entries", ENOMEM); goto done; }
            entries = grown;
            capacity = next;
        }
        struct cache_entry *current = &entries[count];
        memset(current, 0, sizeof(*current));
        memcpy(current->id, entry->d_name, sizeof(current->id));
        if (fstatat(cachefd, current->id, &current->st, AT_SYMLINK_NOFOLLOW) < 0) {
            system_error("file_io_failed", "cannot inspect download cache entry", errno);
            goto done;
        }
        if (!S_ISREG(current->st.st_mode) || current->st.st_nlink != 1 || current->st.st_size < 0) {
            problem("cache_unsafe", "managed download cache entries must be private regular files; no files were deleted");
            goto done;
        }
        if ((uint64_t)current->st.st_size > (uint64_t)INT64_MAX - total) {
            problem("cache_limit_exceeded", "download cache size exceeds supported range"); goto done;
        }
        total += (uint64_t)current->st.st_size;
        if (cache_metadata(current)) goto done;
        count++;
    }
    if (closedir(directory) < 0) { directory = NULL; system_error("file_io_failed", "cannot close download cache directory", errno); goto done; }
    directory = NULL;
    if (count > 1) qsort(entries, count, sizeof(*entries), cache_order);
    if (clearing) {
        for (size_t i = 0; i < count; i++) {
            if (fstatat(cachefd, entries[i].id, &st, AT_SYMLINK_NOFOLLOW) < 0) {
                system_error("file_io_failed", "cannot recheck download cache entry; cleanup may be incomplete", errno); goto done;
            }
            if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_ino != entries[i].st.st_ino || st.st_dev != entries[i].st.st_dev) {
                problem("cache_unsafe", "download cache entry changed; cleanup may be incomplete"); goto done;
            }
            if (unlinkat(cachefd, entries[i].id, 0) < 0) {
                system_error("file_io_failed", "cannot remove download cache entry; cleanup may be incomplete", errno); goto done;
            }
        }
    }
output:
    if (clearing) printf("Cleared %zu download cache entries (%llu bytes) from %s\n", count, (unsigned long long)total, path);
    else if (json) {
        fputs("{\"version\":1,\"path\":", stdout);
        pdn_json_string(stdout, path);
        printf(",\"total_bytes\":%llu,\"entries\":[", (unsigned long long)total);
        for (size_t i = 0; i < count; i++) {
            struct cache_entry *entry = &entries[i];
            if (i) fputc(',', stdout);
            fputs("{\"id\":", stdout); pdn_json_string(stdout, entry->id);
            fputs(",\"distro\":", stdout);
            if (entry->distro) pdn_json_string(stdout, entry->distro); else fputs("null", stdout);
            fputs(",\"mirror\":", stdout);
            if (entry->mirror) pdn_json_string(stdout, entry->mirror); else fputs("null", stdout);
            printf(",\"bytes\":%llu,\"total\":", (unsigned long long)entry->st.st_size);
            if (entry->distro) printf("%zu", entry->total); else fputs("null", stdout);
            printf(",\"updated_at\":%lld}", entry->st.st_mtime > 0 ? (long long)entry->st.st_mtime : 0);
        }
        fputs("]}\n", stdout);
    } else {
        printf("Download cache: %s\n", path);
        for (size_t i = 0; i < count; i++) {
            printf("%s  %s  %s  %llu bytes / ", entries[i].id, entries[i].distro ? entries[i].distro : "unknown",
                   entries[i].mirror ? entries[i].mirror : "unknown", (unsigned long long)entries[i].st.st_size);
            if (entries[i].distro) printf("%zu expected bytes", entries[i].total);
            else fputs("unknown expected bytes", stdout);
            printf("  updated_at=%lld\n", entries[i].st.st_mtime > 0 ? (long long)entries[i].st.st_mtime : 0);
        }
        printf("Total: %zu entries, %llu bytes\n", count, (unsigned long long)total);
    }
    if (fflush(stdout) || ferror(stdout)) { system_error("file_io_failed", "cannot write download cache result", errno ? errno : EIO); goto done; }
    result = 0;
done:
    if (directory) closedir(directory);
    if (lock >= 0) close(lock);
    if (cachefd >= 0) close(cachefd);
    if (basefd >= 0) close(basefd);
    free(entries); free(path); free(absolute); free(base);
    return result;
}

/* HEAD is advisory. Keep every source eligible for a verified GET. */
static int probe_mirrors(const struct distro *distro, size_t count)
{
    CURL *handles[sizeof(distro->mirrors) / sizeof(distro->mirrors[0])] = {0};
    const char *ca = getenv("PDN_CA_BUNDLE");
    struct timespec start, now;
    int winner = -1, running;
    if (count < 2 || cancelled || clock_gettime(CLOCK_MONOTONIC, &start)) return -1;
    CURLM *multi = curl_multi_init();
    if (!multi) return -1;
    for (size_t i = 0; i < count; i++) {
        CURL *curl = curl_easy_init();
        if (!curl) continue;
        if (curl_easy_setopt(curl, CURLOPT_URL, distro->mirrors[i].url) ||
            curl_easy_setopt(curl, CURLOPT_USERAGENT, "proot-distro-nolib/" PDN_VERSION) ||
            curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https") ||
            curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https") ||
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L) ||
            curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L) ||
            curl_easy_setopt(curl, CURLOPT_NOBODY, 1L) ||
            curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 2500L) ||
            (ca && *ca && curl_easy_setopt(curl, CURLOPT_CAINFO, ca)) ||
            curl_multi_add_handle(multi, curl) != CURLM_OK) {
            curl_easy_cleanup(curl);
            continue;
        }
        handles[i] = curl;
    }
    while (!cancelled && curl_multi_perform(multi, &running) == CURLM_OK) {
        CURLMsg *msg;
        int remaining;
        while ((msg = curl_multi_info_read(multi, &remaining))) {
            long code = 0;
            if (msg->msg != CURLMSG_DONE || msg->data.result != CURLE_OK) continue;
            curl_easy_getinfo(msg->easy_handle, CURLINFO_RESPONSE_CODE, &code);
            if (code != 200 && code != 206) continue;
            for (size_t i = 0; i < count; i++)
                if (handles[i] == msg->easy_handle) { winner = (int)i; goto done; }
        }
        if (!running || cancelled || clock_gettime(CLOCK_MONOTONIC, &now)) break;
        long left = 2500 - (now.tv_sec - start.tv_sec) * 1000 - (now.tv_nsec - start.tv_nsec) / 1000000;
        if (left <= 0 || curl_multi_poll(multi, NULL, 0, left > 100 ? 100 : (int)left, NULL) != CURLM_OK)
            break;
    }
 done:
    for (size_t i = 0; i < count; i++) {
        if (!handles[i]) continue;
        curl_multi_remove_handle(multi, handles[i]);
        curl_easy_cleanup(handles[i]);
    }
    curl_multi_cleanup(multi);
    return winner;
}

static int download_mirrors(const struct distro *distro, const struct mirror *mirrors, size_t count,
                            int selected, int probe, const char *path)
{
    unsigned char digest[32];
    char filename[135];
    size_t i;
    int result = -1;
    int stage = open(".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (stage < 0) return system_error("file_io_failed", "cannot open installation stage", errno);
    if (mkdir("../.pdn-downloads", 0700) < 0 && errno != EEXIST) {
        int saved = errno; close(stage); return system_error("file_io_failed", "cannot create download cache", saved);
    }
    int cache = open("../.pdn-downloads", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (cache < 0) { int saved = errno; close(stage); return system_error("file_io_failed", "cannot open download cache", saved); }
    if (strlen(distro->sha256) != 64 || strspn(distro->sha256, "0123456789abcdef") != 64) {
        problem("archive_hash_failed", "invalid pinned archive digest"); goto done;
    }
    if (fchdir(cache) < 0) { system_error("file_io_failed", "cannot enter download cache", errno); goto done; }
    size_t order[sizeof(distro->mirrors) / sizeof(distro->mirrors[0])];
    int first = probe ? probe_mirrors(distro, count) : selected;
    size_t attempts = 0;
    if (first >= 0) order[attempts++] = (size_t)first;
    if (selected < 0) {
        for (i = 0; i < count; i++)
            if ((int)i != first) order[attempts++] = i;
    }
    for (size_t attempt = 0; attempt < attempts; attempt++) {
        i = order[attempt];
        if (cancelled) goto done;
        if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                       (const unsigned char *)mirrors[i].url, strlen(mirrors[i].url), digest)) {
            problem("archive_hash_failed", "cannot identify download URL"); goto done;
        }
        memcpy(filename, distro->sha256, 64);
        filename[64] = '-';
        for (size_t j = 0; j < sizeof(digest); j++) snprintf(filename + 65 + j * 2, 3, "%02x", digest[j]);
        memcpy(filename + 129, ".part", 6);
        printf("Trying mirror: %s\n", mirrors[i].name);
        fflush(stdout);
        int status = download(distro, mirrors[i].url, filename);
        if (status == -2) goto done;
        if (status == 0 && !cancelled) {
            int verified = verify(distro, filename);
            if (verified == -2) goto done;
            if (verified == 0 && !cancelled) {
                if (copy_archive_at(distro, filename, stage, path) < 0 || cancelled) goto done;
                if (fchdir(stage) < 0) { system_error("file_io_failed", "cannot enter installation stage", errno); goto done; }
                verified = verify(distro, path);
                if (fchdir(cache) < 0) { system_error("file_io_failed", "cannot restore download cache", errno); goto done; }
                if (verified < 0 || cancelled) goto done;
                if (unlink(filename) < 0) { system_error("file_io_failed", "cannot remove completed download", errno); goto done; }
                pdn_events_clear_error();
                result = (int)i;
                goto done;
            }
            if (!cancelled && unlink(filename) < 0 && errno != ENOENT) {
                system_error("file_io_failed", "cannot remove corrupt download", errno); goto done;
            }
        }
        if (cancelled) goto done;
        if (attempt + 1 < attempts) fprintf(stderr, "Mirror %s failed; trying the next source.\n", mirrors[i].name);
    }
    error("no mirror provided a verified rootfs archive");
 done:
    if (fchdir(stage) < 0) result = system_error("file_io_failed", "cannot restore installation stage", errno);
    close(cache);
    close(stage);
    return result;
}

const char *pdn_safe_archive_path(const char *path)
{
    const char *p, *start;
    if (!path) return NULL;
    while (!strncmp(path, "./", 2)) path += 2;
    if (!*path || *path == '/' || strlen(path) > 4096) return NULL;
    for (start = p = path; ; p++) {
        if (*p && *p != '/') continue;
        if ((p - start == 2 && !strncmp(start, "..", 2)) ||
            (p - start == 1 && *start == '.') || (p == start && *p)) return NULL;
        if (!*p) return path;
        start = p + 1;
    }
}

int pdn_convert_hardlink(struct archive_entry *entry)
{
    const char *target = pdn_safe_archive_path(archive_entry_hardlink(entry));
    const char *name = pdn_safe_archive_path(archive_entry_pathname(entry)), *p;
    size_t depth = 0;
    char *relative;
    if (!target || target[strlen(target) - 1] == '/' || !name || name[strlen(name) - 1] == '/' || !strcmp(target, name))
        return problem("archive_unsafe", "unsafe archive hardlink");
    for (p = name; *p; p++) if (*p == '/') depth++;
    relative = malloc(depth * 3 + strlen(target) + 1);
    if (!relative) return problem("out_of_memory", "out of memory");
    relative[0] = '\0';
    while (depth--) strcat(relative, "../");
    strcat(relative, target);
    archive_entry_set_hardlink(entry, NULL);
    archive_entry_set_filetype(entry, AE_IFLNK);
    archive_entry_set_size(entry, 0);
    archive_entry_set_symlink(entry, relative);
    free(relative);
    return 0;
}

static int extract(const struct distro *distro, const char *path)
{
    struct archive *input = archive_read_new(), *output = archive_write_disk_new();
    struct archive_entry *entry;
    const void *block;
    size_t size;
    la_int64_t offset, total = 0;
    int status, result = -1, entries = 0;
    int custom = is_generic(distro);
    pdn_events_stage("extracting");
    if (!input || !output) { problem("out_of_memory", "out of memory"); goto done; }
    archive_read_support_filter_none(input);
    archive_read_support_filter_gzip(input);
    archive_read_support_filter_xz(input);
    archive_read_support_filter_zstd(input);
    archive_read_support_format_tar(input);
    archive_write_disk_set_options(output, ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME |
        ARCHIVE_EXTRACT_SECURE_SYMLINKS | ARCHIVE_EXTRACT_SECURE_NODOTDOT |
        ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS | ARCHIVE_EXTRACT_NO_OVERWRITE);
    if (archive_read_open_filename(input, path, 65536) != ARCHIVE_OK) {
        archive_problem(input, 0); goto done;
    }
    while ((status = archive_read_next_header(input, &entry)) == ARCHIVE_OK) {
        mode_t type = archive_entry_filetype(entry);
        if (cancelled) goto done;
        la_int64_t declared = archive_entry_size(entry), end = 0;
        if (++entries > (custom ? 1000000 : 100000) || declared < 0 ||
            (!custom && declared > 256 * 1024 * 1024) ||
            declared > distro->extracted_limit - total) {
            problem("archive_limit_exceeded", "archive exceeds extraction limits"); goto done;
        }
        total += declared;
        if (type != AE_IFREG && type != AE_IFDIR && type != AE_IFLNK &&
            !archive_entry_hardlink(entry)) { problem("archive_unsupported", "unsupported archive entry"); goto done; }
        const char *name = archive_entry_pathname(entry);
        if (name && (!strcmp(name, ".") || !strcmp(name, "./")) && type == AE_IFDIR) continue;
        if (!pdn_safe_archive_path(name)) { problem("archive_unsafe", "unsafe archive path"); goto done; }
        if (archive_entry_hardlink(entry)) {
            if (pdn_convert_hardlink(entry) < 0) goto done;
            declared = 0;
        }
        archive_entry_set_perm(entry, (archive_entry_perm(entry) & 01777) | (type == AE_IFDIR ? 0700 : 0));
        if (archive_write_header(output, entry) != ARCHIVE_OK) {
            archive_problem(output, 1); goto done;
        }
        while ((status = archive_read_data_block(input, &block, &size, &offset)) == ARCHIVE_OK) {
            if (cancelled) goto done;
            if (offset < end || offset > declared || size > (uint64_t)(declared - offset)) {
                problem("archive_corrupt", "invalid archive data block"); goto done;
            }
            end = offset + (la_int64_t)size;
            if (archive_write_data_block(output, block, size, offset) != ARCHIVE_OK) {
                archive_problem(output, 1); goto done;
            }
        }
        if (status != ARCHIVE_EOF) { archive_problem(input, 0); goto done; }
        if (archive_write_finish_entry(output) != ARCHIVE_OK) { archive_problem(output, 1); goto done; }
    }
    if (status != ARCHIVE_EOF) { archive_problem(input, 0); goto done; }
    result = 0;
done:
    if (input) archive_read_free(input);
    if (output && archive_write_close(output) != ARCHIVE_OK) { if (!pdn_events_has_error()) archive_problem(output, 1); result = -1; }
    if (output) archive_write_free(output);
    return result;
}

static int write_config(int parent, const char *name, const char *text)
{
    int fd = openat(parent, name, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
    size_t size = strlen(text);
    int result = 0;
    if (fd < 0) return system_error("rootfs_configuration_failed", "cannot write rootfs network configuration", errno);
    while (size) {
        if (cancelled) { result = -1; break; }
        ssize_t n = write(fd, text, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            result = system_error("rootfs_configuration_failed", "cannot write rootfs network configuration", n ? errno : EIO);
            break;
        }
        text += n;
        size -= (size_t)n;
    }
    if (close(fd) < 0) { if (!result) system_error("rootfs_configuration_failed", "cannot write rootfs network configuration", errno); result = -1; }
    return result;
}

static int open_directory_at(int parent, const char *name)
{
    if (mkdirat(parent, name, 0755) < 0 && errno != EEXIST) return system_error("rootfs_configuration_failed", "cannot write rootfs network configuration", errno);
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) system_error("rootfs_configuration_failed", "cannot write rootfs network configuration", errno);
    return fd;
}

static int append_certificate(FILE *output, int parent, const char *name, size_t *total)
{
    char buffer[8192];
    size_t count;
    int result = 0;
    int flags = O_RDONLY | O_CLOEXEC;
    if (parent != AT_FDCWD) {
        struct stat st;
        if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) < 0)
            return system_error("rootfs_configuration_failed", "cannot inspect system certificate", errno);
        if (!S_ISREG(st.st_mode) || !st.st_size) return 0;
        flags |= O_NOFOLLOW;
    }
    int fd = openat(parent, name, flags);
    if (fd < 0) return system_error("rootfs_configuration_failed", "cannot read certificate bundle", errno);
    FILE *input = fdopen(fd, "rb");
    if (!input) {
        int saved = errno;
        close(fd);
        return system_error("rootfs_configuration_failed", "cannot read certificate bundle", saved);
    }
    for (;;) {
        errno = 0;
        count = fread(buffer, 1, sizeof(buffer), input);
        int saved = errno;
        if (ferror(input)) { system_error("rootfs_configuration_failed", "cannot read certificate bundle", saved); result = -1; break; }
        if (!count) break;
        if ((*total += count) > 8 * 1024 * 1024) { problem("rootfs_configuration_failed", "certificate bundle exceeds limit"); result = -1; break; }
        errno = 0;
        if (fwrite(buffer, 1, count, output) != count) { system_error("rootfs_configuration_failed", "cannot write certificate bundle", errno); result = -1; break; }
    }
    if (fputc('\n', output) == EOF) { if (!result) system_error("rootfs_configuration_failed", "cannot write certificate bundle", errno); result = -1; }
    fclose(input);
    return result;
}

static int seed_certificates(int etc, int preserve)
{
    int ssl = open_directory_at(etc, "ssl"), certs = -1, fd = -1, result = -1;
    FILE *output = NULL;
    DIR *directory = NULL;
    struct dirent *entry;
    struct stat st;
    size_t total = 0;
    const char *bundle = getenv("PDN_CA_BUNDLE");
    if (ssl < 0) goto done;
    certs = open_directory_at(ssl, "certs");
    if (certs < 0) goto done;
    if (fstatat(certs, "ca-certificates.crt", &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!preserve && (!S_ISREG(st.st_mode) || !st.st_size))
            problem("rootfs_configuration_failed", "/etc/ssl/certs/ca-certificates.crt must be a non-empty regular file");
        else result = 0;
        goto done;
    }
    if (errno != ENOENT) { system_error("rootfs_configuration_failed", "cannot inspect certificate bundle", errno); goto done; }
    fd = openat(certs, "ca-certificates.crt", O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) { system_error("rootfs_configuration_failed", "cannot create certificate bundle", errno); goto done; }
    output = fdopen(fd, "wb");
    if (!output) { int saved = errno; close(fd); system_error("rootfs_configuration_failed", "cannot open certificate bundle", saved); goto done; }
    if (bundle && *bundle) {
        if (append_certificate(output, AT_FDCWD, bundle, &total) < 0) goto done;
    } else {
        const char *stores[] = { "/apex/com.android.conscrypt/cacerts", "/system/etc/security/cacerts" };
        for (size_t i = 0; i < sizeof(stores) / sizeof(stores[0]) && !total; i++) {
            directory = opendir(stores[i]);
            if (!directory) {
                if (i == 0) continue;
                system_error("rootfs_configuration_failed", "cannot read system certificates", errno);
                goto done;
            }
            int parent = dirfd(directory);
            for (;;) {
                errno = 0;
                entry = readdir(directory);
                if (!entry) {
                    if (!errno) break;
                    system_error("rootfs_configuration_failed", "cannot list system certificates", errno);
                    goto done;
                }
                if (entry->d_name[0] == '.') continue;
                if (append_certificate(output, parent, entry->d_name, &total) < 0) goto done;
            }
            closedir(directory);
            directory = NULL;
        }
    }
    result = total ? 0 : problem("rootfs_configuration_failed", "certificate bundle is empty");
 done:
    if (directory) closedir(directory);
    if (output && fclose(output) != 0) { if (!result) system_error("rootfs_configuration_failed", "cannot write certificate bundle", errno); result = -1; }
    if (certs >= 0) close(certs);
    if (ssl >= 0) close(ssl);
    return result;
}

static int configure(const struct distro *distro, const struct mirror *mirror)
{
    char repositories[2048];
    const char *base = mirror->packages ? mirror->packages : mirror->base;
    int config = -1, extra = -1, result = -1, length;
    int etc = is_generic(distro) ? open_directory_at(AT_FDCWD, "etc") :
        open("etc", O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    pdn_events_stage("configuring");
    if (etc < 0) return system_error("rootfs_configuration_failed", "missing etc directory", errno);
    if (is_generic(distro)) {
        result = seed_certificates(etc, 1);
    } else if (!strcmp(distro->name, "alpine")) {
        length = snprintf(repositories, sizeof(repositories), "%s/v3.24/main\n%s/v3.24/community\n", base, base);
        config = openat(etc, "apk", O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (config < 0) { system_error("rootfs_configuration_failed", "cannot write rootfs network configuration", errno); goto done; }
        if (length < 0 || (size_t)length >= sizeof(repositories)) { problem("rootfs_configuration_failed", "rootfs network configuration exceeds limit"); goto done; }
        result = write_config(config, "repositories", repositories);
    } else if (!strcmp(distro->name, "arch")) {
        config = open_directory_at(etc, "pacman.d");
        length = snprintf(repositories, sizeof(repositories), "Server = %s/$arch/$repo\n", base);
        if (length < 0 || (size_t)length >= sizeof(repositories) || config < 0) goto done;
        size_t i, used = (size_t)length;
        for (i = 0; i < 5 && distro->mirrors[i].name; i++) {
            const struct mirror *next = &distro->mirrors[i];
            if (!strcmp(next->name, mirror->name)) continue;
            length = snprintf(repositories + used, sizeof(repositories) - used,
                              "Server = %s/$arch/$repo\n", next->packages ? next->packages : next->base);
            if (length < 0 || (size_t)length >= sizeof(repositories) - used) goto done;
            used += (size_t)length;
        }
        if (write_config(config, "mirrorlist", repositories) < 0) goto done;
        result = write_config(etc, "pacman.conf",
            "[options]\nArchitecture = aarch64\nHoldPkg = pacman glibc\nCheckSpace\n"
            "ParallelDownloads = 1\nDisableSandboxFilesystem\nDisableSandboxSyscalls\n"
            "SigLevel = Required DatabaseOptional\nLocalFileSigLevel = Optional\n"
            "[core]\nInclude = /etc/pacman.d/mirrorlist\n"
            "[extra]\nInclude = /etc/pacman.d/mirrorlist\n"
            "[alarm]\nInclude = /etc/pacman.d/mirrorlist\n"
            "[aur]\nInclude = /etc/pacman.d/mirrorlist\n");
    } else {
        config = open_directory_at(etc, "apt");
        if (config < 0 || seed_certificates(etc, 0) < 0) goto done;
        extra = open_directory_at(config, "sources.list.d");
        if (extra < 0) goto done;
        int ubuntu = !strcmp(distro->name, "ubuntu");
        if (ubuntu)
            length = snprintf(repositories, sizeof(repositories),
                "Types: deb\nURIs: %s\nSuites: noble noble-updates noble-backports noble-security\n"
                "Components: main universe restricted multiverse\nSigned-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg\n", base);
        else
            length = snprintf(repositories, sizeof(repositories),
                "Types: deb\nURIs: %s/debian\nSuites: trixie trixie-updates\nComponents: main\n"
                "Signed-By: /usr/share/keyrings/debian-archive-keyring.pgp\n\n"
                "Types: deb\nURIs: %s/debian-security\nSuites: trixie-security\nComponents: main\n"
                "Signed-By: /usr/share/keyrings/debian-archive-keyring.pgp\n", base, base);
        if (length < 0 || (size_t)length >= sizeof(repositories)) goto done;
        if (write_config(extra, ubuntu ? "ubuntu.sources" : "debian.sources", repositories) < 0) goto done;
        close(extra);
        extra = open_directory_at(config, "apt.conf.d");
        if (extra < 0) goto done;
        if (!ubuntu && unlinkat(extra, "docker-clean", 0) < 0 && errno != ENOENT) { system_error("rootfs_configuration_failed", "cannot write rootfs network configuration", errno); goto done; }
        result = write_config(extra, "99pdn", "APT::Sandbox::User \"root\";\nAcquire::https::CaInfo \"/etc/ssl/certs/ca-certificates.crt\";\n");
    }
    if (result == 0) {
        int status = fstatat(etc, "resolv.conf", &st, AT_SYMLINK_NOFOLLOW);
        if (status == 0 && is_generic(distro)) goto done;
        if (status < 0 && errno != ENOENT) result = system_error("rootfs_configuration_failed", "cannot inspect rootfs DNS configuration", errno);
        else if (status == 0 && S_ISLNK(st.st_mode) && unlinkat(etc, "resolv.conf", 0) < 0)
            result = system_error("rootfs_configuration_failed", "cannot replace rootfs DNS symlink", errno);
    }
    if (result == 0) result = write_config(etc, "resolv.conf", "nameserver 223.5.5.5\nnameserver 1.1.1.1\n");
 done:
    if (extra >= 0) close(extra);
    if (config >= 0) close(config);
    close(etc);
    if (result != 0) return pdn_events_has_error() ? error("cannot write rootfs network configuration") : problem("rootfs_configuration_failed", "cannot write rootfs network configuration");
    return 0;
}

int pdn_login(int argc, char *const argv[]);

static int initialize_arch(void)
{
    char *root = realpath(".", NULL), *temp = realpath("../..", NULL);
    int status;
    pid_t child, waited;
    if (!root || !temp) { free(root); free(temp); return problem("keyring_initialization_failed", "cannot resolve staging rootfs"); }
    pdn_events_stage("initializing");
    puts("Initializing Arch Linux ARM package keys...");
    fflush(stdout);
    child = fork();
    if (child == 0) {
        pdn_events_disable();
        const char *proot_tmp = getenv("PROOT_TMP_DIR"), *tmp = getenv("TMPDIR");
        if ((!proot_tmp || !*proot_tmp) && (!tmp || !*tmp)) setenv("PROOT_TMP_DIR", temp, 1);
        char *args[] = {"pdn", "login", "--rootfs", root, "--", "/bin/sh", "-c",
                       "pacman-key --init && pacman-key --populate archlinuxarm", NULL};
        _exit(pdn_login(8, args));
    }
    free(root); free(temp);
    if (child < 0) return problem("keyring_initialization_failed", "cannot start keyring initialization");
    do {
        waited = waitpid(child, &status, 0);
        if (waited < 0 && errno == EINTR && cancelled) kill(child, SIGTERM);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return problem("keyring_initialization_failed", "Arch keyring initialization failed");
    return 0;
}

int pdn_install_as(const char *name, const char *local_archive, const char *mirror_name, const char *alias,
                   const char *url, const char *sha256, const char *image)
{
    struct distro distro;
    char digest[65];
    pdn_events_stage("preparing");
    int oci = !strcasecmp(name, "oci");
    if ((image && (!oci || !*image)) || (oci && (sha256 || url || !!local_archive == !!image || !alias)))
        return problem("invalid_argument", "oci requires --as NAME and exactly one of --archive or --image") != 0;
    if (oci || !strcasecmp(name, "custom")) {
        if (!oci && (!alias || mirror_name || !!url == !!local_archive))
            return problem("invalid_argument", "custom requires --as and one archive or URL") != 0;
        distro = (struct distro){.name = oci ? "oci" : "custom", .version = "unknown", .sha256 = sha256,
                                 .size = CUSTOM_LIMIT, .extracted_limit = CUSTOM_LIMIT, .timeout = 1800};
    } else if (find_distro(name, &distro) < 0) return problem("distro_unknown", "unknown distro; run pdn list --available") != 0;
    const char *instance_name = alias ? alias : distro.name;
    if (!pdn_instance_valid_name(instance_name)) return problem("name_invalid", "invalid instance name; use at most 128 ASCII name characters") != 0;
    if (local_archive && mirror_name) return problem("invalid_arguments", "archive and mirror options are mutually exclusive") != 0;
    const struct mirror *mirrors = distro.mirrors;
    size_t count = 0, i;
    while (count < 5 && mirrors[count].name) count++;
    int selected = -1, downloaded = 0;
    int probe = !image && mirror_name && !strcasecmp(mirror_name, "auto");
    if (mirror_name && !image && !probe) {
        for (i = 0; i < count; i++)
            if (!strcasecmp(mirror_name, mirrors[i].name)) { selected = (int)i; break; }
        if (selected < 0) return problem("mirror_invalid", "unknown mirror; run pdn mirrors") != 0;
    }
    errno = 0;
    char *base = pdn_rootfs_base(), *archive = NULL;
    int base_errno = errno;
    char stage[64] = {0};
    int cwd = -1, basefd = -1, lock = -1, staged = 0, result = 1;
    struct sigaction action = {0}, old_int, old_term;
    cancelled = 0;
    if (!base || !*base) {
        int missing = !base && base_errno == ENOMEM;
        free(base);
        return problem(missing ? "out_of_memory" : "directory_missing", "set " PDN_ROOTFS_ENV " or HOME") != 0;
    }
    if (local_archive && !(archive = !strcmp(local_archive, "-") ? strdup("-") : realpath(local_archive, NULL))) {
        int saved = errno; free(base); return system_error("file_io_failed", "local archive not found", saved) != 0;
    }
    cwd = open(".", O_DIRECTORY | O_CLOEXEC);
    if (cwd < 0) { system_error("file_io_failed", strerror(errno), errno); goto done; }
    if (mkdirs(base) < 0) { rootfs_error("create", base, errno); goto done; }
    if (chdir(base) < 0) { rootfs_error("enter", base, errno); goto done; }
    basefd = open(".", O_DIRECTORY | O_CLOEXEC);
    if (basefd < 0) { rootfs_error("open", base, errno); goto done; }
    lock = open(".pdn-install.lock", O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (lock < 0) {
        int saved = errno;
        rootfs_error("create install lock in", base, saved);
        pdn_events_system_problem("lock_failed", "Cannot create install lock", "Check the rootfs directory and retry", saved);
        goto done;
    }
    struct stat lock_stat;
    if (fstat(lock, &lock_stat) < 0 || !S_ISREG(lock_stat.st_mode) || lock_stat.st_nlink != 1 || lock_stat.st_uid != getuid()) {
        problem("lock_failed", "install lock must be a private regular file"); goto done;
    }
    if (flock(lock, LOCK_EX | LOCK_NB) < 0) {
        int saved = errno;
        if (saved == EWOULDBLOCK || saved == EAGAIN)
            problem("operation_busy", "cannot acquire install lock; another install may be running");
        else system_error("lock_failed", "cannot acquire install lock; another install may be running", saved);
        goto done;
    }
    int existing = exists_distro(instance_name);
    if (existing < 0) goto done;
    if (existing) { problem("rootfs_exists", "rootfs already exists; no files changed"); goto done; }
    int identity = pdn_recovery_begin(basefd, stage, sizeof(stage), instance_name);
    staged = *stage != 0;
    if (identity < 0) goto done;
    action.sa_handler = cancel_install;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, &old_int);
    sigaction(SIGTERM, &action, &old_term);
    if (chdir(stage) < 0) { system_error("file_io_failed", "cannot enter installation directory", errno); goto restore; }
    printf("Installing %s %s (ARM64)...\n", distro.name, distro.version);
    fflush(stdout);
    if (pdn_recovery_phase(basefd, stage, archive ? "copying" : "downloading") < 0) goto restore;
    if (!image) {
        if (archive) {
            if (copy_archive(&distro, archive, "rootfs.tar.gz") != 0) goto restore;
        } else if (url) {
            if (download(&distro, url, "rootfs.tar.gz") != 0) goto restore;
        } else {
            downloaded = download_mirrors(&distro, mirrors, count, selected, probe, "rootfs.tar.gz");
            if (downloaded < 0) goto restore;
        }
        free(archive);
        archive = realpath("rootfs.tar.gz", NULL);
        if (pdn_recovery_phase(basefd, stage, "verifying") < 0) goto restore;
        puts(distro.sha256 ? "Verifying SHA256..." : "Computing SHA256...");
        if (!archive) { system_error("file_io_failed", "cannot resolve staged archive", errno); goto restore; }
        if (cancelled || verify_archive(&distro, archive, digest) != 0 || cancelled) goto restore;
    }
    if (mkdir("rootfs", 0700) < 0 || chdir("rootfs") < 0) { system_error("file_io_failed", "cannot create extracted rootfs", errno); goto restore; }
    if (!image) puts("Extracting rootfs...");
    if (pdn_recovery_phase(basefd, stage, "extracting") < 0) goto restore;
    if (image) {
        if (pdn_oci_pull(image, mirror_name, digest, &cancelled) || cancelled) goto restore;
    } else if ((oci ? pdn_oci_import(archive, &cancelled) : extract(&distro, archive)) != 0 || cancelled) goto restore;
    if (pdn_recovery_phase(basefd, stage, "configuring") < 0) goto restore;
    if (configure(&distro, &mirrors[downloaded]) != 0 || cancelled) goto restore;
    if (!strcmp(distro.name, "arch") && initialize_arch() < 0) goto restore;
    if (cancelled) goto restore;
    int instancefd = open(".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (instancefd < 0) { system_error("instance_metadata_failed", "cannot open staged instance", errno); goto restore; }
    /* Custom URLs may contain credentials. Record only the staged archive digest. */
    int from_mirror = !local_archive && !url && !image;
    int metadata_result = pdn_instance_create(instancefd, instance_name, distro.name, distro.version,
                                             digest, from_mirror ? "mirror" : "archive",
                                             from_mirror ? mirrors[downloaded].url : NULL);
    close(instancefd);
    if (metadata_result < 0 || cancelled) goto restore;
    if (fchdir(basefd) < 0) { system_error("publish_failed", "cannot enter rootfs directory", errno); goto restore; }
    existing = exists_distro(instance_name);
    if (existing < 0) goto restore;
    if (existing) { problem("rootfs_exists", "rootfs appeared during installation; refusing to replace it"); goto restore; }
    if (pdn_recovery_phase(basefd, stage, "publishing") < 0) goto restore;
    pdn_events_stage("publishing");
    {
        char source[sizeof(stage) + 8];
        snprintf(source, sizeof(source), "%s/rootfs", stage);
        if (syscall(SYS_renameat2, basefd, source, basefd, instance_name, 1) < 0) {
            if (errno == EEXIST) problem("rootfs_exists", "cannot finish installation");
            else system_error("publish_failed", "cannot finish installation", errno);
            goto restore;
        }
    }
    printf("%s installed. Run: pdn login %s\n", instance_name, instance_name);
    result = 0;
restore:
    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGTERM, &old_term, NULL);
    if (cancelled) result = 128 + cancelled;
done:
    if (staged && fchdir(basefd) == 0 && nftw(stage, remove_entry, 16, FTW_DEPTH | FTW_PHYS) < 0)
        fprintf(stderr, "pdn: could not remove staging directory: %s\n", stage);
    if (cwd >= 0) { if (fchdir(cwd) < 0) result = 1; close(cwd); }
    if (lock >= 0) close(lock);
    if (basefd >= 0) close(basefd);
    free(archive); free(base);
    if (cancelled) pdn_events_cancelled(cancelled);
    return result;
}

int pdn_install(const char *name, const char *local_archive, const char *mirror_name)
{
    return pdn_install_as(name, local_archive, mirror_name, NULL, NULL, NULL, NULL);
}
