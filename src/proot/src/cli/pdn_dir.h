#ifndef PDN_DIR_H
#define PDN_DIR_H

#include <dirent.h>
#include <errno.h>
#include <unistd.h>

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
