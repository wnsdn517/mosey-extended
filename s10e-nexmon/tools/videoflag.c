// videoflag: switches off MoseyApp's rewrite of received videos.
//
// MoseyApp writes a received iPhone video again in full to add the location tag (flag 45832977).
// On a large video that takes longer than Quick Share waits, and the transfer "fails" at 100 %;
// mp4loc adds the tag in place instead. The app reads its flags from a file GMS writes for it
// (app_phenotype_shared/<dir>/<name>.pb; an override in phenotype.db did not reach it):
//   u64 1 | varint n, header (names the config package) | varint m, raw deflate of m bytes:
//   varint count, then per flag varint (name delta << 3 | type) and the value; type 0 false,
//   1 true, 2 varint, 3 eight bytes, 4 and 5 length and bytes.
// Only the type bits of that one flag change. A file in any other form is left alone.
//
//   videoflag          switch the rewrite off    exit 0: changed, 1: nothing to change, 2: error
//   videoflag -r       switch it back on         (same)
//   videoflag -w CMD   switch it off now and whenever GMS writes the file, then run CMD with sh;
//                      leaves the file alone while OFF_FILE exists
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <zlib.h>

#define ROOT      "/data/data/com.google.android.gms/app_phenotype_shared"
#define PACKAGE   "mosey_app_android#com.google.android.mosey"
#define FLAG      45832977ull
#define OFF_FILE  "/data/adb/mosey-extended/no_video_tag"
#define FILE_MAX  (64u << 10)
#define FLAGS_MAX (1u << 20)
#define DIRS_MAX  8

static int varint(const unsigned char *p, size_t n, size_t *at, uint64_t *v)
{
    *v = 0;
    for (int shift = 0; shift < 64 && *at < n; shift += 7) {
        unsigned char c = p[(*at)++];
        *v |= (uint64_t)(c & 127) << shift;
        if (c < 128)
            return 0;
    }
    return -1;
}

/* Offset of the key of FLAG in the flag list, if it is a boolean there; else -1. */
static long find_flag(const unsigned char *p, size_t n)
{
    size_t at = 0;
    uint64_t count, name = 0, key, v;
    long found = -1;
    if (varint(p, n, &at, &count))
        return -1;
    for (uint64_t i = 0; i < count; i++) {
        size_t here = at;
        if (varint(p, n, &at, &key))
            return -1;
        name += key >> 3;
        switch (key & 7) {
        case 0:
        case 1:
            if (name == FLAG)
                found = (long)here;
            break;
        case 2:
            if (varint(p, n, &at, &v))
                return -1;
            break;
        case 3:
            if (n - at < 8)
                return -1;
            at += 8;
            break;
        case 4:
        case 5:
            if (varint(p, n, &at, &v) || v > n - at)
                return -1;
            at += (size_t)v;
            break;
        default:
            return -1;
        }
    }
    return at == n ? found : -1;         /* the whole list must have been understood */
}

/* Replaces the file, keeping owner, mode and SELinux label. */
static int replace_file(const char *path, const unsigned char *data, size_t n)
{
    struct stat st;
    char tmp[4096], label[256];
    if (stat(path, &st) < 0)
        return -1;
    ssize_t label_n = lgetxattr(path, "security.selinux", label, sizeof(label));
    snprintf(tmp, sizeof(tmp), "%s.videoflag", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    bool ok = write(fd, data, n) == (ssize_t)n && fchown(fd, st.st_uid, st.st_gid) == 0 &&
              fchmod(fd, st.st_mode & 0777) == 0 &&
              (label_n <= 0 || fsetxattr(fd, "security.selinux", label, (size_t)label_n, 0) == 0) &&
              fsync(fd) == 0;
    close(fd);
    if (ok && rename(tmp, path) == 0)
        return 0;
    unlink(tmp);
    return -1;
}

/* 0: the flag was changed to `on`, 1: nothing to change (or not this app's file), 2: error */
static int set_flag(const char *path, bool on, bool *ours)
{
    static unsigned char in[FILE_MAX], out[FILE_MAX], packed[FILE_MAX], flags[FLAGS_MAX];
    *ours = false;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 1;
    ssize_t n = read(fd, in, sizeof(in));
    close(fd);
    if (n < 16 || n == (ssize_t)sizeof(in) || memcmp(in, "\1\0\0\0\0\0\0\0", 8))
        return 1;
    size_t at = 8;
    uint64_t head, body;
    if (varint(in, (size_t)n, &at, &head) || head > (size_t)n - at ||
        !memmem(in + at, (size_t)head, PACKAGE, strlen(PACKAGE)))
        return 1;
    *ours = true;
    at += (size_t)head;
    size_t length_at = at;
    if (varint(in, (size_t)n, &at, &body) || body != (size_t)n - at)
        return 1;

    z_stream z = { .next_in = in + at, .avail_in = (uInt)body,
                   .next_out = flags, .avail_out = sizeof(flags) };
    if (inflateInit2(&z, -15) != Z_OK)
        return 2;
    int r = inflate(&z, Z_FINISH);
    size_t flags_n = z.total_out;
    bool whole = r == Z_STREAM_END && z.avail_in == 0;
    inflateEnd(&z);
    long key = whole ? find_flag(flags, flags_n) : -1;
    if (key < 0 || (flags[key] & 7) == (on ? 1 : 0))
        return 1;
    flags[key] = (unsigned char)((flags[key] & ~7) | (on ? 1 : 0));

    z_stream d = { .next_in = flags, .avail_in = (uInt)flags_n,
                   .next_out = packed, .avail_out = sizeof(packed) };
    if (deflateInit2(&d, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        return 2;
    r = deflate(&d, Z_FINISH);
    size_t packed_n = d.total_out;
    deflateEnd(&d);
    if (r != Z_STREAM_END || length_at + 10 + packed_n > sizeof(out))
        return 2;
    memcpy(out, in, length_at);
    size_t o = length_at;
    for (uint64_t v = packed_n;; v >>= 7) {
        out[o++] = (unsigned char)((v & 127) | (v > 127 ? 128 : 0));
        if (v <= 127)
            break;
    }
    memcpy(out + o, packed, packed_n);
    return replace_file(path, out, o + packed_n) == 0 ? 0 : 2;
}

static char g_dirs[DIRS_MAX][512];
static int g_ndirs;

/* Handles every .pb in one folder; true when the app's flag file is among them. */
static bool do_dir(const char *dir, bool on, int *result)
{
    DIR *d = opendir(dir);
    bool found = false;
    struct dirent *e;
    while (d && (e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (n <= 3 || strcmp(e->d_name + n - 3, ".pb"))
            continue;
        char path[4096];
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        bool ours;
        int r = set_flag(path, on, &ours);
        found |= ours;
        if (r == 0) {
            printf("video rewrite %s: %s\n", on ? "on" : "off", path);
            *result = 0;
        } else if (r == 2) {
            fprintf(stderr, "videoflag: %s: %s\n", path, strerror(errno));
            if (*result != 0)
                *result = 2;
        }
    }
    if (d)
        closedir(d);
    return found;
}

/* Looks through all folders and remembers those holding the app's flag file. */
static int scan(bool on)
{
    int result = 1;
    g_ndirs = 0;
    DIR *d = opendir(ROOT);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        char dir[512];
        if (e->d_name[0] == '.' ||
            snprintf(dir, sizeof(dir), "%s/%s", ROOT, e->d_name) >= (int)sizeof(dir))
            continue;
        if (do_dir(dir, on, &result) && g_ndirs < DIRS_MAX)
            strcpy(g_dirs[g_ndirs++], dir);
    }
    if (d)
        closedir(d);
    return result;
}

static int watch(const char *cmd)
{
    int in = -1, watched = 0;
    for (;;) {
        if (access(OFF_FILE, F_OK) == 0) {
            sleep(60);
            continue;
        }
        int result = 1;
        if (!watched) {                      /* all folders: slow (S10e: 3700 files, 15 s) */
            if (in >= 0)
                close(in);
            in = inotify_init1(IN_CLOEXEC);
            if (in < 0)
                return 2;
            result = scan(false);
            for (int i = 0; i < g_ndirs; i++)
                watched += inotify_add_watch(in, g_dirs[i], IN_CLOSE_WRITE | IN_MOVED_TO) >= 0;
        }
        for (int i = 0; i < g_ndirs; i++)    /* also catches a write between scan and watch */
            do_dir(g_dirs[i], false, &result);
        fflush(stdout);
        if (result == 0 && system(cmd) != 0)
            fprintf(stderr, "videoflag: command failed\n");
        if (!watched) {
            sleep(300);                      /* not there yet: storage locked, app not set up */
            continue;
        }
        /* wait for a write; look through everything again now and then (new folders) */
        struct pollfd p = { .fd = in, .events = POLLIN };
        if (poll(&p, 1, 6 * 3600 * 1000) <= 0) {
            watched = 0;
            continue;
        }
        sleep(1);                            /* GMS writes several files in one go */
        char ev[8192];
        if (read(in, ev, sizeof(ev)) <= 0)
            watched = 0;
    }
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "-w"))
        return watch(argv[2]);
    if (argc == 1)
        return scan(false);
    if (argc == 2 && !strcmp(argv[1], "-r"))
        return scan(true);
    fprintf(stderr, "usage: videoflag [-r | -w CMD]\n");
    return 2;
}
