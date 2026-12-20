#ifdef PDN_CHROOT_ONLY
#include <linux/capability.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cli/pdn_chroot.h"
#include "cli/pdn_events.h"

/* Walk one component at a time. Pin the final file or directory through mount().
 * Never create a target inside a previously mounted host tree. */
static int target_fd(int root, const char *path, int directory, int create)
{
    char buffer[PATH_MAX], *rest = buffer, *part;
    if (strlcpy(buffer, path, sizeof(buffer)) >= sizeof(buffer)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int fd = root;
    while ((part = strsep(&rest, "/"))) {
        if (!*part || !strcmp(part, ".") || !strcmp(part, "..")) {
            errno = EINVAL;
            return -1;
        }
        int dir = rest || directory;
        if (create && dir && mkdirat(fd, part, 0755) && errno != EEXIST) return -1;
        int next = openat(fd, part, O_PATH | O_NOFOLLOW | O_CLOEXEC | (dir ? O_DIRECTORY : 0));
        if (next < 0 && create && !dir && errno == ENOENT)
            next = openat(fd, part, O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (next < 0) return -1;
        if (fd != root) close(fd);
        fd = next;
    }
    struct stat st;
    if (fstat(fd, &st)) return -1;
    if (!directory && !S_ISREG(st.st_mode)) { errno = EINVAL; return -1; }
    return fd;
}

static int attach(int fd, const char *source, const char *type, unsigned long flags, const char *data)
{
    char path[64];
    if (fd < 0) return -1;
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    if (mount(source, path, type, flags, data)) return -1;
    close(fd);
    return 0;
}

static int bind_device(int dev, const char *source, int optional)
{
    struct stat st;
    if (stat(source, &st)) return optional && errno == ENOENT ? 0 : -1;
    if (!S_ISCHR(st.st_mode)) { errno = ENODEV; return -1; }
    return attach(target_fd(dev, strrchr(source, '/') + 1, 0, 1), source, NULL, MS_BIND, NULL);
}

static const char *minimal_dev(int root)
{
    if (attach(target_fd(root, "dev", 1, 1), "tmpfs", "tmpfs",
               MS_NOSUID | MS_NOEXEC, "mode=755")) return "/dev";
    int dev = target_fd(root, "dev", 1, 0);
    if (dev < 0) return "/dev";
    const char *devices[] = {"/dev/null", "/dev/zero", "/dev/full", "/dev/random",
                             "/dev/urandom", "/dev/tty", NULL};
    for (int i = 0; devices[i]; i++)
        if (bind_device(dev, devices[i], 1)) return devices[i];
    if (attach(target_fd(dev, "pts", 1, 1), "/dev/pts", NULL, MS_BIND, NULL)) return "/dev/pts";
    if (attach(target_fd(dev, "shm", 1, 1), "tmpfs", "tmpfs",
               MS_NOSUID | MS_NODEV | MS_NOEXEC, "mode=1777")) return "/dev/shm";
    if (symlinkat("/proc/self/fd", dev, "fd") ||
        symlinkat("/proc/self/fd/0", dev, "stdin") ||
        symlinkat("/proc/self/fd/1", dev, "stdout") ||
        symlinkat("/proc/self/fd/2", dev, "stderr")) return "/dev/fd";
    struct stat st;
    if (!fstatat(dev, "pts/ptmx", &st, AT_SYMLINK_NOFOLLOW)) {
        if (!S_ISCHR(st.st_mode)) { errno = ENODEV; return "/dev/pts/ptmx"; }
        if (symlinkat("pts/ptmx", dev, "ptmx")) return "/dev/ptmx";
    } else if (errno != ENOENT || bind_device(dev, "/dev/ptmx", 0)) return "/dev/ptmx";
    if (!fstatat(dev, "block", &st, AT_SYMLINK_NOFOLLOW)) {
        errno = EEXIST;
        return "/dev/block";
    }
    if (errno != ENOENT) return "/dev/block";
    close(dev);
    return NULL;
}

static int limit_capabilities(void)
{
    const unsigned keep = (1U << CAP_CHOWN) | (1U << CAP_DAC_OVERRIDE) |
        (1U << CAP_FOWNER) | (1U << CAP_FSETID) | (1U << CAP_KILL) |
        (1U << CAP_SETGID) | (1U << CAP_SETUID) | (1U << CAP_NET_BIND_SERVICE);
    /* Probe the running kernel, including capabilities newer than the NDK.
     * Keep SETPCAP effective until the bounding set is restricted. */
    for (int cap = 0; ; cap++) {
        int present = prctl(PR_CAPBSET_READ, cap, 0L, 0L, 0L);
        if (present < 0) {
            if (errno == EINVAL && cap > CAP_SETFCAP) break;
            return -1;
        }
        if (present && (cap >= 32 || !(keep & (1U << cap))) &&
            prctl(PR_CAPBSET_DROP, cap, 0L, 0L, 0L)) return -1;
    }
    struct __user_cap_header_struct header = { _LINUX_CAPABILITY_VERSION_3, 0 };
    struct __user_cap_data_struct data[_LINUX_CAPABILITY_U32S_3] = {0};
    if (syscall(SYS_capget, &header, data)) return -1;
    data[0].effective &= keep;
    data[0].permitted &= keep;
    data[0].inheritable = 0;
    memset(&data[1], 0, sizeof(data[1]));
    return syscall(SYS_capset, &header, data);
}

static int below(const char *path, const char *base)
{
    size_t n = strlen(base);
    return !strncmp(path, base, n) && (!path[n] || path[n] == '/');
}

static const char *start_guest(const char *path, int locked, const PdnOptions *o, const PdnIdentity *id,
                               char *const command[])
{
    if (unshare(CLONE_NEWNS)) return "unshare";
    if (mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) return "private mounts";

    /* Mount targets must belong to the cloned namespace. The parent's
     * descriptor still pins the original mount and holds the shared lock. */
    int root = open(path, O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat before, after;
    if (root < 0 || fstat(locked, &before) || fstat(root, &after)) return "rootfs";
    if (before.st_dev != after.st_dev || before.st_ino != after.st_ino) {
        errno = ESTALE;
        return "rootfs";
    }
    close(locked);

    int targets[PDN_OPTION_MAX], dirs[PDN_OPTION_MAX];
    const char *paths[PDN_OPTION_MAX];
    for (int i = 0; i < o->bind_count; i++) {
        char *dest = strchr(o->binds[i], ':');
        *dest++ = 0;
        paths[i] = dest + 1;
        if (below(dest, "/dev") || below(dest, "/sys") || below(dest, "/proc")) {
            errno = EINVAL;
            return dest;
        }
        for (int j = 0; j < i; j++) {
            if (below(paths[i], paths[j]) || below(paths[j], paths[i])) {
                errno = EINVAL;
                return dest;
            }
        }
        struct stat st;
        if (stat(o->binds[i], &st)) return o->binds[i];
        dirs[i] = S_ISDIR(st.st_mode);
        targets[i] = target_fd(root, paths[i], dirs[i], 1);
        if (targets[i] < 0) return dest;
    }
    unsigned long safe = MS_NOSUID | MS_NODEV | MS_NOEXEC;
    if (attach(target_fd(root, "proc", 1, 1), "proc", "proc", safe, NULL)) return "/proc";
    if (attach(target_fd(root, "sys", 1, 1), "/sys", NULL, MS_BIND, NULL)) return "/sys";
    if (!o->danger) {
        if (attach(target_fd(root, "sys", 1, 0), NULL, NULL,
                   MS_BIND | MS_REMOUNT | MS_RDONLY | safe, NULL)) return "/sys (read-only)";
        const char *failure = minimal_dev(root);
        if (failure) return failure;
    } else {
        if (attach(target_fd(root, "dev", 1, 1), "/dev", NULL, MS_BIND, NULL)) return "/dev";
        if (attach(target_fd(root, "dev/pts", 1, 0), "/dev/pts", NULL, MS_BIND, NULL)) return "/dev/pts";
        if (attach(target_fd(root, "dev/shm", 1, 0), "tmpfs", "tmpfs", safe, "mode=1777")) return "/dev/shm";
    }
    for (int i = 0; i < o->bind_count; i++) {
        if (attach(targets[i], o->binds[i], NULL, MS_BIND, NULL)) return paths[i];
        /* Reopen to refer to the new mount, not the covered inode. */
        if (o->bind_kind[i] == 'r' &&
            attach(target_fd(root, paths[i], dirs[i], 0), NULL, NULL,
                   MS_BIND | MS_REMOUNT | MS_RDONLY | MS_NOSUID | MS_NODEV, NULL))
            return paths[i];
    }

    if (fchdir(root) || chroot(".") || chdir("/")) return "chroot";
    close(root);
    if (!o->danger && limit_capabilities()) return "capabilities";
    if (o->user) {
        unsigned uid, gid;
        gid_t groups[] = {3003, 3004};
        if (sscanf(id->ids, "%u:%u", &uid, &gid) != 2) { errno = EINVAL; return "user"; }
        if (setgroups(uid ? 2 : 0, groups) || setgid(gid) || setuid(uid)) return "user";
    }
    const char *shell = id->shell ? id->shell :
        (!command[0] && !access("/bin/bash", X_OK) ? "/bin/bash" : "/bin/sh");
    if (unsetenv("LD_PRELOAD") || unsetenv("LD_LIBRARY_PATH") || unsetenv("ENV") || unsetenv("BASH_ENV") ||
        setenv("HOME", id->home ? id->home : "/root", 1) ||
        setenv("USER", id->name ? id->name : "root", 1) ||
        setenv("LOGNAME", id->name ? id->name : "root", 1) ||
        setenv("SHELL", shell, 1) || setenv("TMPDIR", "/tmp", 1) ||
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1))
        return "environment";
    for (int i = 0; i < o->env_count; i++)
        if (putenv(o->env[i])) return "environment";
    if (o->workdir) {
        if (chdir(o->workdir)) return o->workdir;
    } else if (!command[0] && chdir(getenv("HOME")) && chdir("/")) return "home";
    if (command[0]) execvp(command[0], command);
    else execl(shell, shell, "-l", (char *)NULL);
    return command[0] ? command[0] : shell;
}

static int problem(const char *stage, int error)
{
    fprintf(stderr, "chdn: %s: %s\n", stage, strerror(error));
    pdn_events_system_problem("chroot_failed", stage, "Check root privileges, guest paths and mount support", error);
    return 2;
}

int pdn_chroot(const char *path, int root, const PdnOptions *options, const PdnIdentity *identity,
               char *const command[])
{
    int channel[2], status;
    struct { int error; char stage[256]; } failure = {0};
    pdn_events_stage("starting");
    if (pipe2(channel, O_CLOEXEC)) return problem("pipe", errno);
    pid_t child = fork();
    if (!child) {
        close(channel[0]);
        pdn_events_disable();
        const char *stage = start_guest(path, root, options, identity, command);
        failure.error = errno;
        snprintf(failure.stage, sizeof(failure.stage), "%s", stage);
        while (write(channel[1], &failure, sizeof(failure)) < 0 && errno == EINTR) {}
        _exit(2);
    }
    int saved = errno;
    close(channel[1]);
    if (child < 0) { close(channel[0]); return problem("fork", saved); }
    /* EOF on successful exec. Keep the instance lock in this parent. */
    ssize_t n;
    do n = read(channel[0], &failure, sizeof(failure)); while (n < 0 && errno == EINTR);
    saved = errno;
    close(channel[0]);
    if (!n) pdn_events_guest_loaded();
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR) return problem("waitpid", errno);
    if (n < 0) return problem("read", saved);
    if (n) return problem(failure.stage, failure.error);
    int sig = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
    int code = sig ? 128 + sig : WEXITSTATUS(status);
    pdn_events_guest_exit(code, sig);
    return code;
}
#endif
