/* MirrorFS - Ánh xạ thư mục nguồn tin cậy từ config.txt. */
#define _GNU_SOURCE 1
#define FUSE_USE_VERSION 31
#include <fuse.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

static char root[PATH_MAX];

/* Thành viên 1: cấu hình và ánh xạ đường dẫn. */
static int load_config(void)
{
    char line[PATH_MAX];
    FILE *f = fopen("config.txt", "r");
    if (!f) return -1;
    int ok = fgets(line, sizeof line, f) != NULL &&
             (strpbrk(line, "\r\n") != NULL || feof(f));
    fclose(f);
    if (!ok) return -1;
    line[strcspn(line, "\r\n")] = '\0';

    struct stat st;
    if (!realpath(line, root)) return -1;
    return stat(root, &st) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
}

/* Ghép đường dẫn và kiểm tra thư mục cha bằng realpath(). */
static int map_path(char out[PATH_MAX], const char *path)
{
    if (!path || path[0] != '/') return -EINVAL;
    int n = snprintf(out, PATH_MAX, "%s%s", root, path);
    if (n < 0 || n >= PATH_MAX) return -ENAMETOOLONG;
    if (!strcmp(path, "/")) return 0;

    /* Tách tại dấu '/' cuối: chỉ thư mục cha cần tồn tại. */
    char *name = strrchr(out, '/');
    if (!name[1] || !strcmp(name + 1, ".") || !strcmp(name + 1, ".."))
        return -EINVAL;
    *name = '\0';
    char actual[PATH_MAX];
    int r = 0;
    if (!realpath(out, actual))
        r = -errno;
    else if (strcmp(out, actual) != 0)
        r = -ELOOP;
    *name = '/';
    if (r < 0) return r;

    /* Tên cuối có thể chưa tồn tại (create/mkdir). */
    struct stat st;
    if (lstat(out, &st) < 0) return errno == ENOENT ? 0 : -errno;
    if (S_ISLNK(st.st_mode)) return -ELOOP;
    return S_ISREG(st.st_mode) || S_ISDIR(st.st_mode) ? 0 : -EOPNOTSUPP;
}

/* Thành viên 1 (tiếp): metadata và liệt kê thư mục. */
static int fs_getattr(const char *path, struct stat *st, struct fuse_file_info *fi)
{
    if (fi) return fstat((int)fi->fh, st) < 0 ? -errno : 0;
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    return lstat(p, st) < 0 ? -errno : 0;
}

static int fs_readdir(const char *path, void *buf, fuse_fill_dir_t fill,
                      off_t offset, struct fuse_file_info *fi,
                      enum fuse_readdir_flags flags)
{
    (void)offset; (void)fi; (void)flags;
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    DIR *d = opendir(p);
    if (!d) return -errno;

    while (1) {
        errno = 0;
        struct dirent *e = readdir(d);
        if (!e) { r = -errno; break; }

        struct stat st;
        if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0) {
            if (errno == ENOENT) continue;
            r = -errno;
            break;
        }
        if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) continue;
        if (fill(buf, e->d_name, NULL, 0, 0)) break;
    }
    closedir(d);
    return r;
}

/* Thời gian truy cập/sửa đổi (touch) và quyền truy cập (chmod). */
static int fs_utimens(const char *path, const struct timespec tv[2],
                      struct fuse_file_info *fi)
{
    if (fi) return futimens((int)fi->fh, tv) < 0 ? -errno : 0;
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    return utimensat(AT_FDCWD, p, tv, AT_SYMLINK_NOFOLLOW) < 0 ? -errno : 0;
}

static int fs_chmod(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    /* ponytail: chỉ giữ rwx như create/mkdir; bỏ setuid/setgid/sticky. */
    if (fi) return fchmod((int)fi->fh, mode & 0777) < 0 ? -errno : 0;
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    return chmod(p, mode & 0777) < 0 ? -errno : 0;
}

/* Dung lượng ổ đĩa (df) lấy từ filesystem chứa thư mục nguồn. */
static int fs_statfs(const char *path, struct statvfs *st)
{
    (void)path;
    return statvfs(root, st) < 0 ? -errno : 0;
}

/* Thành viên 2: mở, đọc và đóng file. */
static int open_file(const char *path, mode_t mode, int flags,
                     struct fuse_file_info *fi)
{
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    int fd = open(p, flags | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, mode & 0777);
    if (fd < 0) return -errno;

    struct stat st;
    r = fstat(fd, &st) < 0 ? -errno : 0;
    if (r == 0 && !S_ISREG(st.st_mode)) r = -EOPNOTSUPP;
    if (r < 0) { close(fd); return r; }

    fi->fh = fd;
    fi->direct_io = 1;
    return 0;
}

static int fs_open(const char *path, struct fuse_file_info *fi)
{
    return open_file(path, 0, fi->flags & ~(O_CREAT | O_EXCL), fi);
}

static int fs_read(const char *path, char *buf, size_t size, off_t offset,
                   struct fuse_file_info *fi)
{
    if (size > INT_MAX || offset < 0) return -EINVAL;
    (void)path;
    ssize_t n = pread((int)fi->fh, buf, size, offset);
    return n < 0 ? -errno : (int)n;
}

static int fs_release(const char *path, struct fuse_file_info *fi)
{
    (void)path;
    return close((int)fi->fh) < 0 ? -errno : 0;
}

/* Thành viên 3: tạo, ghi và thay đổi kích thước file. */
static int fs_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    return open_file(path, mode, fi->flags | O_CREAT, fi);
}

static int fs_write(const char *path, const char *buf, size_t size, off_t offset,
                    struct fuse_file_info *fi)
{
    if (size > INT_MAX || offset < 0) return -EINVAL;
    (void)path;
    ssize_t n;
    if (fi->flags & O_APPEND)
        n = write((int)fi->fh, buf, size);
    else
        n = pwrite((int)fi->fh, buf, size, offset);
    return n < 0 ? -errno : (int)n;
}

static int fs_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
    if (size < 0) return -EINVAL;
    if (fi) return ftruncate((int)fi->fh, size) < 0 ? -errno : 0;

    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    return truncate(p, size) < 0 ? -errno : 0;
}

/* Thành viên 4: quản lý tên file và thư mục. */
static int fs_mkdir(const char *path, mode_t mode)
{
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    return mkdir(p, mode & 0777) < 0 ? -errno : 0;
}

static int fs_unlink(const char *path)
{
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    return unlink(p) < 0 ? -errno : 0;
}

static int fs_rmdir(const char *path)
{
    if (!strcmp(path, "/")) return -EBUSY;
    char p[PATH_MAX];
    int r = map_path(p, path);
    if (r < 0) return r;
    return rmdir(p) < 0 ? -errno : 0;
}

static int fs_rename(const char *from, const char *to, unsigned int flags)
{
    if (!strcmp(from, "/") || !strcmp(to, "/")) return -EBUSY;
    if (flags != 0 && flags != RENAME_NOREPLACE) return -EOPNOTSUPP;
    char a[PATH_MAX], b[PATH_MAX];
    int r = map_path(a, from);
    if (r < 0) return r;
    r = map_path(b, to);
    if (r < 0) return r;
    if (flags == 0)
        return rename(a, b) < 0 ? -errno : 0;
    return renameat2(AT_FDCWD, a, AT_FDCWD, b, flags) < 0 ? -errno : 0;
}

/* Thành viên 1: đăng ký callback và khởi chạy FUSE. */
static const struct fuse_operations ops = {
    .getattr = fs_getattr, .readdir = fs_readdir, .read = fs_read,
    .open = fs_open, .create = fs_create, .write = fs_write,
    .release = fs_release, .truncate = fs_truncate,
    .mkdir = fs_mkdir, .unlink = fs_unlink,
    .rmdir = fs_rmdir, .rename = fs_rename,
    .utimens = fs_utimens, .chmod = fs_chmod, .statfs = fs_statfs
};

/* Hai thư mục phải tách biệt để tránh mount đệ quy. */
static int contains(const char *parent, const char *child)
{
    size_t n = strlen(parent);
    return !strcmp(parent, "/") ||
           (!strncmp(parent, child, n) && (child[n] == '/' || !child[n]));
}

int main(int argc, char **argv)
{
    int debug = argc == 3 && !strcmp(argv[2], "-d");
    if (argc != 2 && !(argc == 3 && (debug || !strcmp(argv[2], "-f")))) {
        fprintf(stderr, "Usage: %s MOUNTPOINT [-f|-d]\n", argv[0]);
        return 1;
    }
    if (load_config() < 0) {
        fprintf(stderr, "Invalid config.txt or source directory\n");
        return 1;
    }

    char mount[PATH_MAX];
    struct stat st;
    if (!realpath(argv[1], mount) || stat(mount, &st) < 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "Mountpoint must be an existing directory.\n");
        return 1;
    }
    if (contains(root, mount) || contains(mount, root)) {
        fprintf(stderr, "Source and mountpoint must be separate.\n");
        return 1;
    }

    char *args[] = { argv[0], "-f", "-s", "-o",
                     "rw,default_permissions,nosuid,nodev,noexec", mount, NULL, NULL };
    int n = 6;
    if (debug) args[n++] = "-d"; /* libfuse in từng request từ kernel. */
    umask(0); /* Kernel đã áp dụng umask của người gọi. */
    printf("MirrorFS Lite | Source: %s -> %s\n", root, mount);
    fflush(stdout); /* -d ghi log ra stderr; in banner trước. */
    return fuse_main(n, args, &ops, NULL);
}
