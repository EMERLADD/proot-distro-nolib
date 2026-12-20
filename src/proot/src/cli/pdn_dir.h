#ifndef PDN_DIR_H
#define PDN_DIR_H

#include <dirent.h>
#include <errno.h>
#include <unistd.h>

#ifdef PDN_CHROOT_ONLY
#define PDN_MANAGER "chdn"
#define PDN_ROOTFS_ENV "CHDN_ROOTFS_DIR"
#else
#define PDN_MANAGER "pdn"
#define PDN_ROOTFS_ENV "PDN_ROOTFS_DIR"
#endif
#define PDN_ROOTFS_DEFAULT ".local/share/" PDN_MANAGER "/rootfs"

char *pdn_rootfs_base(void);

/* Consume fd even when fdopendir fails. Preserve open/dup errors too. */
static inline DIR *pdn_fdopendir(int fd)
{
    if (fd < 0) return NULL;
    DIR *dir = fdopendir(fd);
    if (!dir) {
        int saved = errno;
        close(fd);
        errno = saved;
    }
    return dir;
}

#endif
