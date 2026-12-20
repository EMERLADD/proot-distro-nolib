#include "pdn_oci.h"
#include "pdn_dir.h"
#include "pdn_events.h"

#include <archive.h>
#include <curl/curl.h>
#include <mbedtls/md.h>
#include <ctype.h>
#include <unistd.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define JSON_LIMIT (8 * 1024 * 1024)
#define BYTE_LIMIT (INT64_C(4) << 30)
#define DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
#define BLOBS "../oci/blobs/sha256/"

static int fail(const char *message)
{
    if (!pdn_events_has_error())
        pdn_events_problem("archive_invalid", message, "Check the OCI or Docker image archive");
    fprintf(stderr, "pdn: %s\n", message);
    return -1;
}

/* In-place JSON decoding. Nodes are in preorder, next skips the entire
 * subtree. Strings borrow the caller's mutable input for the document's life. */
struct node {
    char type;
    char *key, *text;
    unsigned next;
};

struct parser {
    unsigned char *p, *end;
    struct node *nodes;
    unsigned used, capacity;
};

static int peek(struct parser *j)
{
    while (j->p < j->end && (*j->p == ' ' || *j->p == '\n' ||
           *j->p == '\r' || *j->p == '\t')) j->p++;
    return j->p < j->end ? *j->p : -1;
}

static int take(struct parser *j, int c)
{
    if (j->p == j->end || *j->p != c) return 0;
    j->p++;
    return 1;
}

static int hex4(struct parser *j)
{
    int n = 0;
    if (j->end - j->p < 4) return -1;
    for (int i = 0; i < 4; i++) {
        int c = *j->p++;
        if (c >= '0' && c <= '9') n = n * 16 + c - '0';
        else if ((c | 32) >= 'a' && (c | 32) <= 'f') n = n * 16 + (c | 32) - 'a' + 10;
        else return -1;
    }
    return n;
}

static int string_value(struct parser *j, char **text)
{
    if (!take(j, '"')) return 0;
    int embedded_nul = 0;
    unsigned char *start = j->p, *out = start;
    while (j->p < j->end) {
        int c = *j->p++;
        if (c == '"') {
            *out = 0;
            /* Accept JSON NUL in unrelated metadata, but never expose a
             * truncated field name, digest or path through the C API. */
            *text = embedded_nul ? NULL : (char *)start;
            return 1;
        }
        if (c < 32) return 0;
        if (c == '\\') {
            if (j->p == j->end) return 0;
            c = *j->p++;
            if (c != 'u') {
                const char *esc = "\"\\/bfnrt", *match = strchr(esc, c);
                if (!c || !match) return 0;
                *out++ = "\"\\/\b\f\n\r\t"[match - esc];
                continue;
            }
            c = hex4(j);
            if (c < 0) return 0;
            if (c == 0) embedded_nul = 1;
            if (c >= 0xd800 && c <= 0xdbff) {
                if (!take(j, '\\') || !take(j, 'u')) return 0;
                int low = hex4(j);
                if (low < 0xdc00 || low > 0xdfff) return 0;
                c = 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
            } else if (c >= 0xdc00 && c <= 0xdfff) return 0;
            if (c < 128) { *out++ = c; continue; }
            int count = c < 2048 ? 1 : c < 65536 ? 2 : 3;
            *out++ = (count == 1 ? 0xc0 : count == 2 ? 0xe0 : 0xf0) | (c >> (6 * count));
            while (count) { count--; *out++ = 0x80 | ((c >> (6 * count)) & 63); }
        } else if (c < 128) *out++ = c;
        else {
            if (c < 0xc2 || c > 0xf4) return 0;
            int count = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
            if (j->end - j->p < count || (c == 0xe0 && *j->p < 0xa0) ||
                (c == 0xed && *j->p >= 0xa0) || (c == 0xf0 && *j->p < 0x90) ||
                (c == 0xf4 && *j->p >= 0x90)) return 0;
            *out++ = c;
            while (count--) {
                if ((*j->p & 0xc0) != 0x80) return 0;
                *out++ = *j->p++;
            }
        }
    }
    return 0;
}

static int digits(struct parser *j)
{
    unsigned char *begin = j->p;
    while (j->p < j->end && *j->p >= '0' && *j->p <= '9') j->p++;
    return begin != j->p;
}

static int value(struct parser *j, char *key, unsigned depth)
{
    int c = peek(j);
    if (c < 0 || depth > 64 || j->used == 131072) return 0;
    if (j->used == j->capacity) {
        j->capacity = j->capacity ? j->capacity * 2 : 64;
        struct node *nodes = realloc(j->nodes, j->capacity * sizeof(*nodes));
        if (!nodes) return 0;
        j->nodes = nodes;
    }
    unsigned index = j->used++;
    j->nodes[index] = (struct node){.type = c, .key = key};
    if (c == '[' || c == '{') {
        j->p++;
        int close = c == '[' ? ']' : '}';
        if (peek(j) != close) {
            do {
                char *name = NULL;
                if (c == '{') {
                    if (peek(j) != '"' || !string_value(j, &name) || peek(j) != ':') return 0;
                    j->p++;
                }
                if (!value(j, name, depth + 1)) return 0;
                peek(j);
            } while (take(j, ','));
        }
        if (!take(j, close)) return 0;
    } else if (c == '"') {
        if (!string_value(j, &j->nodes[index].text)) return 0;
    } else if (c == 't' || c == 'f' || c == 'n') {
        const char *word = c == 't' ? "true" : c == 'f' ? "false" : "null";
        while (*word) if (!take(j, *word++)) return 0;
    } else {
        take(j, '-');
        if (!take(j, '0') && !digits(j)) return 0;
        if (take(j, '.') && !digits(j)) return 0;
        if (take(j, 'e') || take(j, 'E')) {
            if (!take(j, '+')) take(j, '-');
            if (!digits(j)) return 0;
        }
    }
    j->nodes[index].next = j->used;
    return 1;
}

static struct node *parse_json(char *data, size_t size)
{
    if (!size || size > JSON_LIMIT) return NULL;
    struct parser j = {.p = (unsigned char *)data, .end = (unsigned char *)data + size};
    if (value(&j, NULL, 0) && peek(&j) == -1) return j.nodes;
    free(j.nodes);
    return NULL;
}

static struct node *field(struct node *nodes, unsigned object, const char *key)
{
    if (nodes[object].type != '{') return NULL;
    for (unsigned i = object + 1; i < nodes[object].next; i = nodes[i].next)
        if (nodes[i].key && !strcmp(nodes[i].key, key)) return nodes + i;
    return NULL;
}

static const char *string_field(struct node *nodes, unsigned object, const char *key)
{
    struct node *n = field(nodes, object, key);
    return n ? n->text : NULL;
}

static int remove_child(int parent, const char *name, unsigned depth);

static int clear_directory(int fd, unsigned depth)
{
    DIR *dir = pdn_fdopendir(openat(fd, ".", DIR_FLAGS));
    if (!dir) return -1;
    int result = 0;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) { if (errno) result = -1; break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (remove_child(fd, entry->d_name, depth) < 0) { result = -1; break; }
    }
    closedir(dir);
    return result;
}

static int remove_child(int parent, const char *name, unsigned depth)
{
    struct stat st;
    if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) < 0)
        return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return unlinkat(parent, name, 0);
    if (depth >= 256) return -1;
    int fd = openat(parent, name, DIR_FLAGS);
    if (fd < 0) return -1;
    int result = clear_directory(fd, depth + 1);
    close(fd);
    return result ? -1 : unlinkat(parent, name, AT_REMOVEDIR);
}

enum pass { OUTER, WHITEOUTS, CONTENT };

static int write_file(struct archive *input, int parent, const char *name,
                      mode_t mode, int64_t size, volatile sig_atomic_t *cancelled)
{
    int fd = openat(parent, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return fail("cannot create image file or duplicate outer entry");
    int result = -1;
    const void *block;
    size_t length;
    int64_t offset, end = 0;
    int status;
    while ((status = archive_read_data_block(input, &block, &length, &offset)) == ARCHIVE_OK) {
        if (*cancelled || offset < end || offset > size || length > (uint64_t)(size - offset)) goto done;
        end = offset + length;
        while (length) {
            ssize_t n = pwrite(fd, block, length, offset);
            if (n <= 0) goto done;
            block = (const char *)block + n;
            offset += n;
            length -= n;
        }
    }
    if (status == ARCHIVE_EOF && !ftruncate(fd, size) && !fchmod(fd, mode & 01777)) result = 0;
done:
    if (close(fd)) result = -1;
    return result ? fail("cannot extract image file or invalid data block") : 0;
}

static int apply_entry(struct pdn_oci_root *root, struct archive *input,
                       struct archive_entry *entry, enum pass pass, const char *name)
{
    char path[4097];
    strcpy(path, name); /* bounded by pdn_safe_archive_path */
    mode_t type = archive_entry_filetype(entry);
    size_t length = strlen(path);
    if (path[length - 1] == '/') {
        if (type != AE_IFDIR) return fail("unsafe trailing slash on image entry");
        path[length - 1] = 0;
    }
    char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    int marker = pass != OUTER && !strncmp(base, ".wh.", 4);
    int opaque = marker && !strcmp(base, ".wh..wh..opq");
    if (marker && !opaque && (!base[4] || !strcmp(base + 4, ".") ||
        !strcmp(base + 4, "..") || !strncmp(base, ".wh..wh.", 8)))
        return fail("invalid or unsupported whiteout marker");
    if (marker != (pass == WHITEOUTS)) return 0;

    int parent = dup(root->fd), result = -1;
    if (parent < 0) return fail("cannot open image directory");
    unsigned depth = 0;
    for (char *part = path; part < base; ) {
        char *slash = strchr(part, '/');
        *slash = 0;
        if (++depth > 250 || (pass != OUTER && !strncmp(part, ".wh.", 4))) goto done;
        if (!marker && mkdirat(parent, part, 0755) && errno != EEXIST) goto done;
        int child = openat(parent, part, DIR_FLAGS);
        if (child < 0) {
            if (marker && errno == ENOENT) result = 0;
            goto done;
        }
        close(parent);
        parent = child;
        part = slash + 1;
    }
    if (marker) {
        result = opaque ? clear_directory(parent, 0) : remove_child(parent, base + 4, 0);
        goto done;
    }
    struct stat st;
    int directory = type == AE_IFDIR && !fstatat(parent, base, &st, AT_SYMLINK_NOFOLLOW)
                    && S_ISDIR(st.st_mode);
    if (pass == CONTENT && !directory && remove_child(parent, base, 0)) goto done;
    if (type == AE_IFDIR) {
        if (depth >= 250 || (!directory && mkdirat(parent, base, 0700))) goto done;
        int fd = openat(parent, base, DIR_FLAGS);
        if (fd < 0) goto done;
        result = fchmod(fd, pass == OUTER ? 0700 : (archive_entry_perm(entry) & 01777) | 0700);
        close(fd);
    } else if (type == AE_IFLNK) {
        const char *target = archive_entry_symlink(entry);
        if (target && *target) result = symlinkat(target, parent, base);
    } else {
        result = write_file(input, parent, base, pass == OUTER ? 0600 : archive_entry_perm(entry),
                            archive_entry_size(entry), root->cancelled);
    }
done:
    close(parent);
    if (result && !pdn_events_has_error()) return fail("unsafe image path or cannot replace image entry");
    return result;
}

static int unpack(struct pdn_oci_root *root, const char *path, enum pass pass)
{
    struct archive *input = archive_read_new();
    if (!input) return fail("cannot allocate archive reader");
    archive_read_support_filter_none(input);
    archive_read_support_filter_gzip(input);
    archive_read_support_filter_xz(input);
    archive_read_support_filter_zstd(input);
    archive_read_support_format_tar(input);
    int result = -1, status;
    struct archive_entry *entry;
    if (archive_read_open_filename(input, path, 65536) != ARCHIVE_OK) goto corrupt;
    while ((status = archive_read_next_header(input, &entry)) == ARCHIVE_OK) {
        if (*root->cancelled) goto done;
        int64_t size = archive_entry_size(entry);
        if (++root->entries > 1000000 || size < 0 || size > BYTE_LIMIT - root->bytes) {
            fail("image exceeds extraction limits"); goto done;
        }
        root->bytes += size;
        if (archive_entry_hardlink(entry)) {
            if (pass == OUTER) { fail("outer archive links are unsupported"); goto done; }
            if (pdn_convert_hardlink(entry)) goto done;
        }
        mode_t type = archive_entry_filetype(entry);
        if (type != AE_IFDIR && type != AE_IFREG && !(pass != OUTER && type == AE_IFLNK)) {
            fail("unsupported image archive entry"); goto done;
        }
        const char *name = archive_entry_pathname(entry);
        if (type == AE_IFDIR && name && (!strcmp(name, ".") || !strcmp(name, "./"))) continue;
        name = pdn_safe_archive_path(name);
        if (!name) { fail("unsafe image archive path"); goto done; }
        if (apply_entry(root, input, entry, pass, name)) goto done;
    }
    if (status != ARCHIVE_EOF) goto corrupt;
    result = 0;
    goto done;
corrupt:
    fail("invalid image tar archive (expected tar, gzip, xz or zstd)");
done:
    archive_read_free(input);
    return result;
}

int pdn_oci_extract_layer(struct pdn_oci_root *root, const char *path)
{
    unsigned char magic[4];
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return fail("cannot open image layer");
    ssize_t n = read(fd, magic, sizeof(magic));
    close(fd);
    if (n != 4) return fail("invalid image layer");
    pdn_events_stage("extracting");
    /* Markers apply only to lower layers, regardless of tar entry order.
     * Charge the shared budget once, validating both passes independently. */
    struct pdn_oci_root scan = *root;
    if (unpack(&scan, path, WHITEOUTS)) return -1;
    return unpack(root, path, CONTENT);
}

static int valid_hex(const char *text)
{
    return text && strlen(text) == 64 && strspn(text, "0123456789abcdefABCDEF") == 64;
}

static const char *blob_digest(struct node *nodes, unsigned index)
{
    const char *digest = string_field(nodes, index, "digest");
    if (!digest || strncmp(digest, "sha256:", 7) || !valid_hex(digest + 7)) return NULL;
    return digest + 7;
}

static const char *select_manifest(struct node *nodes, struct node *list)
{
    if (list->type != '[') return NULL;
    const char *fallback = NULL;
    for (unsigned i = list - nodes + 1; i < list->next; i = nodes[i].next) {
        struct node *platform = field(nodes, i, "platform");
        if (!platform) {
            if (&nodes[i] == list + 1 && nodes[i].next == list->next) return blob_digest(nodes, i);
            continue;
        }
        unsigned p = platform - nodes;
        const char *os = string_field(nodes, p, "os");
        const char *arch = string_field(nodes, p, "architecture");
        if (!os || strcmp(os, "linux") || !arch || strcmp(arch, "arm64")) continue;
        struct node *variant = field(nodes, p, "variant");
        if (variant && !variant->text) continue;
        if (!variant || !*variant->text || !strcmp(variant->text, "v8")) return blob_digest(nodes, i);
        if (!fallback) fallback = blob_digest(nodes, i);
    }
    return fallback;
}

static int validate_layers(struct node *nodes, struct node *list)
{
    for (unsigned i = list - nodes + 1; i < list->next; i = nodes[i].next) {
        struct node *media = field(nodes, i, "mediaType");
        if (media && !media->text) return fail("invalid layer mediaType");
        if (!blob_digest(nodes, i)) return fail("invalid OCI layer SHA256 digest");
    }
    return 0;
}

static int layers(struct pdn_oci_root *root, struct node *nodes, struct node *list, int docker)
{
    if (!list || list->type != '[') return fail("missing image layers array");
    if (!docker && validate_layers(nodes, list)) return -1;
    for (unsigned i = list - nodes + 1; i < list->next; i = nodes[i].next) {
        char path[4120];
        const char *hex = NULL;
        if (docker) {
            const char *name = pdn_safe_archive_path(nodes[i].text);
            if (!name || name[strlen(name) - 1] == '/') return fail("unsafe Docker layer path");
            snprintf(path, sizeof(path), "../oci/%s", name);
            if (!strncmp(path, BLOBS, strlen(BLOBS)) && valid_hex(path + strlen(BLOBS)))
                hex = path + strlen(BLOBS);
        } else {
            hex = blob_digest(nodes, i);
            snprintf(path, sizeof(path), BLOBS "%s", hex);
        }
        if (hex && pdn_verify_blob(path, hex)) return -1;
        if (pdn_oci_extract_layer(root, path)) return -1;
    }
    return 0;
}

static struct node *read_json(const char *path, char **data)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    struct node *nodes = NULL;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > JSON_LIMIT) goto done;
    *data = malloc(st.st_size);
    if (!*data) goto done;
    for (off_t pos = 0; pos < st.st_size; ) {
        ssize_t n = read(fd, *data + pos, st.st_size - pos);
        if (n <= 0) goto done;
        pos += n;
    }
    nodes = parse_json(*data, st.st_size);
done:
    close(fd);
    return nodes;
}

static int import_manifest(struct pdn_oci_root *root, int docker)
{
    char path[128];
    strcpy(path, docker ? "../oci/manifest.json" : "../oci/index.json");
    for (unsigned depth = 0; ; depth++) {
        char *data = NULL;
        struct node *nodes = read_json(path, &data);
        int result = -1, follow = 0;
        if (!nodes) fail("missing, oversized or invalid image manifest JSON");
        else if (docker) {
            if (nodes->type != '[' || nodes->next <= 1) fail("invalid Docker manifest array");
            else result = layers(root, nodes, field(nodes, 1, "Layers"), 1);
        } else {
            struct node *index = field(nodes, 0, "manifests");
            if (!index && depth) result = layers(root, nodes, field(nodes, 0, "layers"), 0);
            else if (!index || depth > 2) fail("invalid or too deeply nested OCI index");
            else {
                const char *hex = select_manifest(nodes, index);
                if (!hex) fail("no valid linux/arm64 manifest in OCI index");
                else {
                    snprintf(path, sizeof(path), BLOBS "%s", hex);
                    follow = pdn_verify_blob(path, hex) == 0;
                }
            }
        }
        free(nodes);
        free(data);
        if (!follow) return result;
    }
}

int pdn_oci_import(const char *archive, volatile sig_atomic_t *cancelled)
{
    if (mkdir("../oci", 0700)) return fail("cannot create image staging directory");
    struct pdn_oci_root scratch = {.fd = open("../oci", DIR_FLAGS), .cancelled = cancelled};
    if (scratch.fd < 0) return fail("cannot open image staging directory");
    pdn_events_stage("extracting");
    int result = unpack(&scratch, archive, OUTER);
    close(scratch.fd);
    if (result) return -1;
    struct stat st;
    int docker = stat("../oci/oci-layout", &st) != 0;
    if (!docker && !S_ISREG(st.st_mode)) return fail("invalid oci-layout marker");
    struct pdn_oci_root root = {.fd = open(".", DIR_FLAGS), .cancelled = cancelled};
    if (root.fd < 0) return fail("cannot open staged rootfs");
    result = import_manifest(&root, docker);
    close(root.fd);
    return result;
}

struct registry {
    char prefix[4096], ref[129];
    char *authorization;
    const char *username, *password;
    int direct_token, basic;
    volatile sig_atomic_t *cancelled;
    int plain_http;
};

static int valid_host(const char *host)
{
    size_t n = strspn(host, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-");
    if (!n || host[0] == '.' || host[n-1] == '.' || strstr(host, "..")) return 0;
    if (!host[n]) return 1;
    const char *port = host + n + 1;
    return host[n] == ':' && *port && strlen(port) <= 5 &&
           !port[strspn(port, "0123456789")] && atoi(port) > 0 && atoi(port) <= 65535;
}

static int parse_reference(struct registry *r, const char *image, const char *mirror)
{
    char input[1024], base[2048];
    if (strlen(image) >= sizeof(input)) return -1;
    char *repo = strcpy(input, image), *slash = strchr(repo, '/');
    const char *host = "registry-1.docker.io";
    if (slash) {
        *slash = 0;
        if (strpbrk(repo, ".:") || !strcasecmp(repo, "localhost")) {
            if (!valid_host(repo)) return -1;
            if (strcasecmp(repo, "docker.io")) host = repo;
            repo = slash + 1;
        } else *slash = '/';
    }
    char *digest = strchr(repo, '@');
    if (digest) {
        *digest++ = 0;
        if (strncmp(digest, "sha256:", 7) || !valid_hex(digest + 7)) return -1;
    }
    char *tag = strrchr(repo, ':');
    if (tag) {
        *tag++ = 0;
        if (!*tag || *tag == '.' || *tag == '-' || strlen(tag) > 128 ||
            tag[strspn(tag, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")]) return -1;
    }
    strcpy(r->ref, digest ? digest : tag ? tag : "latest");
    for (const char *p = repo; ; ) {
        size_t n = strspn(p, "abcdefghijklmnopqrstuvwxyz0123456789");
        if (!n) return -1;
        p += n;
        if (!*p) break;
        if (*p == '-') p += strspn(p, "-");
        else if (*p == '_' && p[1] == '_') p += 2;
        else if (*p == '/' || *p == '.' || *p == '_') p++;
        else return -1;
    }
    const char *library = !strcasecmp(host, "registry-1.docker.io") && !strchr(repo, '/') ? "library/" : "";
    const char *endpoint = mirror ? mirror : host;
    r->plain_http = !strncasecmp(endpoint, "http://", 7);
    int scheme = r->plain_http ? 7 : !strncasecmp(endpoint, "https://", 8) ? 8 : 0;
    if (strlen(endpoint) >= sizeof(base) || strpbrk(endpoint, "?#@\\")) return -1;
    for (const unsigned char *p = (const unsigned char *)endpoint; *p; p++)
        if (*p <= 32 || *p == 127) return -1;
    strcpy(base, endpoint + scheme);
    size_t len = strlen(base);
    while (len && base[len-1] == '/') base[--len] = 0;
    slash = strchr(base, '/');
    if (slash && !scheme) return -1;
    if (slash) *slash = 0;
    if (!valid_host(base)) return -1;
    if (slash) *slash = '/';
    snprintf(r->prefix, sizeof(r->prefix), "%s://%s/v2/%s%s",
             r->plain_http ? "http" : "https", base, library, repo);
    return 0;
}

struct response {
    struct registry *registry;
    FILE *file;
    char *data, *challenge;
    size_t used, limit;
    long status;
    int basic_challenge;
};

static size_t registry_header(char *line, size_t size, size_t count, void *arg)
{
    struct response *out = arg;
    size_t n = size * count;
    if (n >= 5 && !strncasecmp(line, "HTTP/", 5)) {
        free(out->challenge);
        out->challenge = NULL;
        out->basic_challenge = 0;
        char *space = memchr(line, ' ', n);
        out->status = space && line + n - space >= 4 ?
            (space[1]-'0')*100 + (space[2]-'0')*10 + space[3]-'0' : 0;
    } else if (n > 17 && !strncasecmp(line, "WWW-Authenticate:", 17)) {
        char *p = line + 17;
        while (p < line + n && isspace((unsigned char)*p)) p++;
        if (line + n - p > 5 && !strncasecmp(p, "Basic", 5) && isspace((unsigned char)p[5]))
            out->basic_challenge = 1;
        if (line + n - p > 6 && !strncasecmp(p, "Bearer", 6) && isspace((unsigned char)p[6])) {
            free(out->challenge);
            out->challenge = strndup(p + 6, line + n - p - 6);
        }
    }
    return n;
}

static size_t registry_write(char *data, size_t size, size_t count, void *arg)
{
    struct response *out = arg;
    size_t n = size * count;
    if (out->status != 200) return n;
    if (*out->registry->cancelled || n > out->limit - out->used) return 0;
    if (out->file) {
        if (fwrite(data, 1, n, out->file) != n) return 0;
    } else memcpy(out->data + out->used, data, n);
    out->used += n;
    return n;
}

static int registry_progress(void *arg, curl_off_t total, curl_off_t current,
                             curl_off_t upload, curl_off_t sent)
{
    struct response *out = arg;
    (void)current; (void)upload; (void)sent;
    if (out->file && out->status == 200)
        pdn_events_progress(out->used, total > 0 ? total : -1);
    return *out->registry->cancelled != 0;
}

static long http_get(struct response *out, const char *url, int token_request)
{
    static const char accept[] = "Accept: application/vnd.oci.image.index.v1+json, "
        "application/vnd.docker.distribution.manifest.list.v2+json, "
        "application/vnd.oci.image.manifest.v1+json, application/vnd.docker.distribution.manifest.v2+json";
    struct registry *r = out->registry;
    const char *protocols = r->plain_http ? "http,https" : "https";
    const char *ca = getenv("PDN_CA_BUNDLE");
    CURL *curl = curl_easy_init();
    struct curl_slist *headers = NULL;
    long status = 0;
    if (!curl) return 0;
    if (!token_request && !out->file && !(headers = curl_slist_append(NULL, accept))) goto done;
    if (!token_request && r->authorization) {
        struct curl_slist *next = curl_slist_append(headers, r->authorization);
        if (!next) goto done;
        headers = next;
    }
#define SET(option, value) do { if (curl_easy_setopt(curl, CURLOPT_##option, value)) goto done; } while (0)
    SET(URL, url);
    SET(PROTOCOLS_STR, protocols);
    SET(REDIR_PROTOCOLS_STR, protocols);
    SET(DISALLOW_USERNAME_IN_URL, 1L);
    SET(HTTPHEADER, headers);
    if (token_request ? r->username != NULL : r->basic) {
        SET(HTTPAUTH, (long)CURLAUTH_BASIC);
        SET(USERNAME, r->username);
        SET(PASSWORD, r->password);
    }
    /* Keep libcurl's default same-origin restriction on Authorization. */
    SET(FOLLOWLOCATION, 1L);
    SET(MAXREDIRS, 5L);
    SET(CONNECTTIMEOUT, 10L);
    SET(TIMEOUT, out->file ? 1800L : 60L);
    SET(MAXFILESIZE_LARGE, (curl_off_t)out->limit);
    if (ca && *ca) SET(CAINFO, ca);
    SET(HEADERFUNCTION, registry_header);
    SET(HEADERDATA, out);
    SET(WRITEFUNCTION, registry_write);
    SET(WRITEDATA, out);
    SET(NOPROGRESS, 0L);
    SET(XFERINFOFUNCTION, registry_progress);
    SET(XFERINFODATA, out);
#undef SET
    if (!*r->cancelled && curl_easy_perform(curl) == CURLE_OK) {
        long redirects = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_COUNT, &redirects);
        if (redirects && status == 401) status = 0;
    }
done:
    curl_easy_cleanup(curl);
    curl_slist_free_all(headers);
    return status;
}

static char *bearer_header(const char *value)
{
    char *header = NULL;
    if (!value || !*value) return NULL;
    for (const unsigned char *p = (const unsigned char *)value; *p; p++)
        if (*p <= 32 || *p >= 127) return NULL;
    return asprintf(&header, "Authorization: Bearer %s", value) < 0 ? NULL : header;
}

static int authenticate(struct registry *r, char *params)
{
    char *realm = NULL, *service = NULL, *scope = NULL;
    while (params) {
        params += strspn(params, " ,\t\r\n");
        if (!*params) break;
        char *key = params;
        params += strcspn(params, " =\t");
        size_t len = params - key;
        params += strspn(params, " \t");
        if (*params++ != '=') return -1;
        key[len] = 0;
        params += strspn(params, " \t");
        if (*params++ != '"') return -1;
        char *value = params, *dst = params;
        while (*params && *params != '"') {
            if (*params == '\\' && *++params == 0) return -1;
            *dst++ = *params++;
        }
        if (!*params) return -1;
        params++;
        *dst = 0;
        if (!strcasecmp(key, "realm")) realm = value;
        if (!strcasecmp(key, "service")) service = value;
        if (!strcasecmp(key, "scope")) scope = value;
    }
    if (!realm || strchr(realm, '#') ||
        (strncasecmp(realm, "https://", 8) && strncasecmp(realm, "http://", 7))) return -1;

    /* Only an explicit HTTP mirror may use its own cleartext token service.
     * Compare through the authority, including the port and trailing slash. */
    if (r->username && strncasecmp(realm, "https://", 8)) {
        if (!r->plain_http || strncasecmp(realm, r->prefix, 8 + strcspn(r->prefix + 7, "/")))
            return -1;
    }

    char *s = service ? curl_easy_escape(NULL, service, 0) : NULL;
    char *q = scope ? curl_easy_escape(NULL, scope, 0) : NULL;
    char *url = NULL, *auth = NULL;
    struct response token = {.registry = r, .limit = 256 * 1024};
    token.data = malloc(token.limit);
    struct node *nodes = NULL;
    if (!token.data || (service && !s) || (scope && !q)) goto done;
    const char *sep = strchr(realm, '?') ? "&" : "?";
    if (asprintf(&url, "%s%s%s%s%s%s%s", realm, s ? sep : "", s ? "service=" : "", s ? s : "",
                 q ? (s ? "&" : sep) : "", q ? "scope=" : "", q ? q : "") < 0) goto done;
    if (http_get(&token, url, 1) != 200 || !(nodes = parse_json(token.data, token.used))) goto done;
    const char *value = string_field(nodes, 0, "token");
    if (!value || !*value) value = string_field(nodes, 0, "access_token");
    auth = bearer_header(value);
done:
    curl_free(s);
    curl_free(q);
    free(url);
    free(nodes);
    free(token.data);
    free(token.challenge);
    free(r->authorization);
    r->authorization = auth;
    r->basic = 0;
    return auth ? 0 : -1;
}

static int registry_get(struct response *out, const char *ref)
{
    char url[4352];
    snprintf(url, sizeof(url), "%s/%s/%s", out->registry->prefix, out->file ? "blobs" : "manifests", ref);
    long status = http_get(out, url, 0);
    struct registry *r = out->registry;
    if (status == 401 && !r->direct_token) {
        if (out->challenge) {
            if (!authenticate(r, out->challenge)) status = http_get(out, url, 0);
        } else if (out->basic_challenge && r->username && !r->basic) {
            free(r->authorization);
            r->authorization = NULL;
            r->basic = 1;
            status = http_get(out, url, 0);
        }
    }
    free(out->challenge);
    out->challenge = NULL;
    if (status == 200) return 0;
    if (!*out->registry->cancelled) {
        char message[96];
        if (status) snprintf(message, sizeof(message), "OCI registry returned HTTP %ld", status);
        else strcpy(message, "OCI registry download failed or exceeded size limit");
        pdn_events_problem("download_failed", message, "Check image reference and registry access");
        fprintf(stderr, "pdn: %s\n", message);
    }
    return -1;
}

static int pull_layers(struct registry *r, struct node *nodes)
{
    struct node *list = field(nodes, 0, "layers");
    if (!list || list->type != '[') return fail("missing image layers array");
    unsigned first = list - nodes + 1;
    if (validate_layers(nodes, list)) return -1;

    struct pdn_oci_root root = {.fd = open(".", DIR_FLAGS), .cancelled = r->cancelled};
    if (root.fd < 0) return fail("cannot open staged rootfs");
    int result = 0;
    for (unsigned i = first; i < list->next && !result; i = nodes[i].next) {
        const char *path = "../layer.blob";
        const char *digest = string_field(nodes, i, "digest");
        struct response blob = {.registry = r, .limit = BYTE_LIMIT};
        blob.file = fopen(path, "wbx");
        if (!blob.file) { result = fail("cannot create staged layer"); break; }
        pdn_events_stage("downloading");
        pdn_events_progress(0, -1);
        result = registry_get(&blob, digest);
        if (fclose(blob.file) && !result) result = fail("cannot finish staged layer");
        if (!result) result = pdn_verify_blob(path, digest + 7);
        if (!result) result = pdn_oci_extract_layer(&root, path);
        if (unlink(path) && !result) result = fail("cannot remove staged layer");
    }
    close(root.fd);
    return result;
}

int pdn_oci_pull(const char *image, const char *mirror, char digest[65], volatile sig_atomic_t *cancelled)
{
    struct registry r = {.cancelled = cancelled};
    if (parse_reference(&r, image, mirror)) {
        pdn_events_problem("invalid_argument", "Invalid OCI image reference or mirror",
                           "Use --image [registry/]repo[:tag] and optionally --mirror HOST|URL");
        return fail("invalid OCI image reference or mirror");
    }
    const char *token = getenv("PDN_OCI_TOKEN");
    const char *user = getenv("PDN_OCI_USERNAME"), *password = getenv("PDN_OCI_PASSWORD");
    if (token && *token) {
        r.direct_token = 1;
        r.authorization = bearer_header(token);
        if (!r.authorization) {
            pdn_events_problem("invalid_argument", "Invalid OCI token", "Check PDN_OCI_TOKEN");
            return fail("invalid OCI token");
        }
    } else if (user && *user && password && *password) {
        if (strchr(user, ':')) {
            pdn_events_problem("invalid_argument", "Invalid OCI username", "Check PDN_OCI_USERNAME");
            return fail("invalid OCI username");
        }
        r.username = user;
        r.password = password;
    }
    struct response manifest = {.registry = &r, .limit = JSON_LIMIT};
    manifest.data = malloc(manifest.limit);
    if (!manifest.data) {
        free(r.authorization);
        return fail("cannot allocate manifest buffer");
    }
    int result = -1;
    pdn_events_stage("downloading");
    for (unsigned depth = 0; depth <= 2; depth++) {
        manifest.used = 0;
        if (registry_get(&manifest, r.ref)) break;
        /* Hash the original bytes before the in-place JSON decoder modifies them. */
        unsigned char hash[32];
        if (mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),
                       (unsigned char *)manifest.data, manifest.used, hash)) {
            fail("cannot hash image manifest");
            break;
        }
        for (unsigned i = 0; i < sizeof(hash); i++) snprintf(digest + i*2, 3, "%02x", hash[i]);
        if (!strncmp(r.ref, "sha256:", 7) && strcasecmp(r.ref + 7, digest)) {
            fail("manifest SHA256 mismatch");
            break;
        }
        struct node *nodes = parse_json(manifest.data, manifest.used);
        if (!nodes) { fail("invalid OCI manifest JSON"); break; }
        struct node *list = field(nodes, 0, "manifests");
        if (!list) {
            result = pull_layers(&r, nodes);
            free(nodes);
            break;
        }
        const char *hex = select_manifest(nodes, list);
        if (!hex || depth == 2) {
            fail(depth == 2 ? "OCI index nesting too deep" : "missing linux/arm64 manifest");
            free(nodes);
            break;
        }
        snprintf(r.ref, sizeof(r.ref), "sha256:%s", hex);
        free(nodes);
    }
    free(manifest.data);
    free(r.authorization);
    return result;
}
