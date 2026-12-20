#ifndef PDN_OCI_H
#define PDN_OCI_H

#include <signal.h>
#include <stdint.h>

struct archive_entry;

/* Common installer checks for staged archives. */
const char *pdn_safe_archive_path(const char *path);
int pdn_convert_hardlink(struct archive_entry *entry);
int pdn_verify_blob(const char *path, const char *expected);

struct pdn_oci_root {
    int fd;
    volatile sig_atomic_t *cancelled;
    int64_t bytes;
    unsigned entries;
};

int pdn_oci_extract_layer(struct pdn_oci_root *root, const char *path);
/* Called from the empty rootfs in a private recovery stage. */
int pdn_oci_import(const char *archive, volatile sig_atomic_t *cancelled);

int pdn_oci_pull(const char *image, const char *mirror, char digest[65], volatile sig_atomic_t *cancelled);

#endif
