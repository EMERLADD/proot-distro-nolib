#ifndef PDN_CHROOT_H
#define PDN_CHROOT_H

#include "cli/pdn_config.h"

int pdn_chroot(const char *path, int rootfd, const PdnOptions *options, const PdnIdentity *identity,
               char *const command[]);

#endif
