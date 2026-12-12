/*
 * LD_PRELOAD shim for immich-server: makes statfs() report f_bsize equal to
 * f_frsize.
 *
 * Why: Docker Desktop's file sharing (VirtioFS/fakeowner) answers statfs with
 * f_bsize = 1 MiB while f_blocks/f_bfree/f_bavail are counted in 4 KiB
 * fragments (f_frsize). POSIX says block counts are in f_frsize units, but
 * Node's fs.statfs() exposes only bsize and Immich computes
 * blocks * bsize, so the storage widget shows the disk 256x too large.
 * On regular Linux filesystems bsize == frsize and this shim is a no-op.
 *
 * Built by scripts/lib.sh (ensure_statfs_shim) inside a throwaway container
 * from the immich-server image, so the glibc ABI matches.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <sys/vfs.h>

#define FIX(buf)                                                     \
    do {                                                             \
        if ((buf)->f_frsize > 0 && (buf)->f_bsize != (buf)->f_frsize) \
            (buf)->f_bsize = (buf)->f_frsize;                        \
    } while (0)

int statfs(const char *path, struct statfs *buf)
{
    static int (*real)(const char *, struct statfs *);
    int rc;

    if (!real)
        real = dlsym(RTLD_NEXT, "statfs");
    rc = real(path, buf);
    if (rc == 0)
        FIX(buf);
    return rc;
}

int fstatfs(int fd, struct statfs *buf)
{
    static int (*real)(int, struct statfs *);
    int rc;

    if (!real)
        real = dlsym(RTLD_NEXT, "fstatfs");
    rc = real(fd, buf);
    if (rc == 0)
        FIX(buf);
    return rc;
}

int statfs64(const char *path, struct statfs64 *buf)
{
    static int (*real)(const char *, struct statfs64 *);
    int rc;

    if (!real)
        real = dlsym(RTLD_NEXT, "statfs64");
    rc = real(path, buf);
    if (rc == 0)
        FIX(buf);
    return rc;
}

int fstatfs64(int fd, struct statfs64 *buf)
{
    static int (*real)(int, struct statfs64 *);
    int rc;

    if (!real)
        real = dlsym(RTLD_NEXT, "fstatfs64");
    rc = real(fd, buf);
    if (rc == 0)
        FIX(buf);
    return rc;
}
