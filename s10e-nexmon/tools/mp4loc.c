// mp4loc: gives an iPhone video the location tag Android reads, without rewriting the video.
//
// An iPhone puts the place into moov/meta as com.apple.quicktime.location.ISO6709; Android's media
// scanner reads moov/udta/(c)xyz. MoseyApp adds that tag by writing the whole file again (S10e: 95 s
// for 700 MB, and Quick Share gives up after 60 s). Here only the index is written: a new moov goes
// to the end of the file and the old one is renamed to "free". The media data does not move, so no
// offsets change, and until the new index is complete on storage the old one stays in force.
//
//   mp4loc FILE...      exit 0: tagged, 1: nothing to do, 2: error
//   mp4loc -w DIR       tag every .mov/.mp4 that is finished in DIR, until killed; not while the
//                       file OFF_FILE exists
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define MOOV_MAX (32u << 20)
#define LOC_KEY  "com.apple.quicktime.location.ISO6709"
#define XYZ      "\xa9xyz"
#define OFF_FILE "/data/adb/mosey-extended/no_video_tag"

extern char **environ;

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put32(unsigned char *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

/* The first child box of the given type in p[0..n); its total size goes to *size. */
static const unsigned char *child(const unsigned char *p, size_t n, const char *type, size_t *size)
{
    size_t off = 0;
    while (off + 8 <= n) {
        size_t len = be32(p + off);
        if (len < 8 || len > n - off)
            return NULL;
        if (!memcmp(p + off + 4, type, 4)) {
            *size = len;
            return p + off;
        }
        off += len;
    }
    return NULL;
}

/* "+37.2479+127.0688+044.923/" -> "+37.2479+127.0688/" (latitude and longitude only) */
static int lat_lon(const unsigned char *v, size_t n, char *out, size_t max)
{
    size_t i = 0;
    for (int part = 0; part < 2; part++) {
        if (i >= n || (v[i] != '+' && v[i] != '-'))
            return -1;
        size_t first = ++i;
        while (i < n && (isdigit(v[i]) || v[i] == '.'))
            i++;
        if (i == first)
            return -1;
    }
    if (i + 2 > max)
        return -1;
    memcpy(out, v, i);
    memcpy(out + i, "/", 2);
    return 0;
}

static int apple_location(const unsigned char *moov, size_t n, char *out, size_t max)
{
    size_t ms, ks, ls;
    const unsigned char *meta = child(moov + 8, n - 8, "meta", &ms);
    if (!meta || ms < 16)
        return -1;
    /* a QuickTime meta box starts with its children, an MPEG-4 one with version and flags */
    size_t skip = be32(meta + 8) == 0 ? 12 : 8;
    const unsigned char *keys = child(meta + skip, ms - skip, "keys", &ks);
    const unsigned char *ilst = child(meta + skip, ms - skip, "ilst", &ls);
    if (!keys || !ilst || ks < 16)
        return -1;
    uint32_t count = be32(keys + 12), index = 0;
    size_t off = 16;
    for (uint32_t i = 1; i <= count && off + 8 <= ks; i++) {
        size_t len = be32(keys + off);
        if (len < 8 || len > ks - off)
            return -1;
        if (len - 8 == strlen(LOC_KEY) && !memcmp(keys + off + 8, LOC_KEY, len - 8))
            index = i;
        off += len;
    }
    if (!index)
        return -1;
    for (off = 8; off + 8 <= ls;) {
        size_t len = be32(ilst + off), ds;
        if (len < 8 || len > ls - off)
            return -1;
        if (be32(ilst + off + 4) == index) {
            const unsigned char *data = child(ilst + off + 8, len - 8, "data", &ds);
            return data && ds > 16 ? lat_lon(data + 16, ds - 16, out, max) : -1;
        }
        off += len;
    }
    return -1;
}

/* A copy of moov with the tag in udta; NULL when it has one already or is not understood. */
static unsigned char *tagged_moov(const unsigned char *moov, size_t n, const char *loc, size_t *out_n)
{
    size_t us = 0, xs, len = strlen(loc), box = 12 + len, keep = 0;
    const unsigned char *udta = child(moov + 8, n - 8, "udta", &us);
    if (udta) {
        if (child(udta + 8, us - 8, XYZ, &xs))
            return NULL;
        /* whole children only: QuickTime may end udta with four zero bytes */
        while (keep + 8 <= us - 8) {
            size_t c = be32(udta + 8 + keep);
            if (c < 8 || c > us - 8 - keep)
                break;
            keep += c;
        }
        if (us - 8 - keep != 0 && !(us - 8 - keep == 4 && be32(udta + 8 + keep) == 0))
            return NULL;
    }
    unsigned char *m = malloc(n + box + 8);
    if (!m)
        return NULL;
    size_t head = udta ? (size_t)(udta - moov) : n;      /* what stays in front of udta */
    size_t tail = udta ? n - head - us : 0;              /* and what follows it */
    size_t usize = 8 + keep + box;
    memcpy(m, moov, head);
    unsigned char *u = m + head;
    put32(u, (uint32_t)usize);
    memcpy(u + 4, "udta", 4);
    if (keep)
        memcpy(u + 8, udta + 8, keep);
    unsigned char *x = u + 8 + keep;
    put32(x, (uint32_t)box);
    memcpy(x + 4, XYZ, 4);
    x[8] = len >> 8;                                     /* text length and language, as MoseyApp */
    x[9] = len;
    x[10] = 0x15;
    x[11] = 0xc7;
    memcpy(x + 12, loc, len);
    if (tail)
        memcpy(u + usize, udta + us, tail);
    *out_n = head + usize + tail;
    put32(m, (uint32_t)*out_n);
    return m;
}

static int tag_file(const char *path)
{
    /* read-only until there is something to write: closing a writable file is an inotify event
       even when nothing was written, and the watcher would look at the file again for ever */
    int result = 2, fd = open(path, O_RDONLY | O_CLOEXEC), out_fd = -1;
    unsigned char *moov = NULL, *fresh = NULL;
    struct stat st;
    if (fd < 0 || fstat(fd, &st) < 0 || !S_ISREG(st.st_mode))
        goto out;
    /* the top-level boxes must cover the file exactly: anything else is unfinished or not MP4 */
    off_t off = 0, moov_off = -1;
    size_t moov_len = 0;
    result = 1;
    while (off < st.st_size) {
        unsigned char h[16];
        ssize_t r = pread(fd, h, sizeof(h), off);
        if (r < 8)
            goto out;
        uint64_t len = be32(h);
        if (len == 1 && r == 16)
            len = (uint64_t)be32(h + 8) << 32 | be32(h + 12);
        if (len < 8 || len > (uint64_t)(st.st_size - off))
            goto out;
        if (!memcmp(h + 4, "moov", 4) && moov_off < 0) {
            if (be32(h) == 1 || len > MOOV_MAX)
                goto out;
            moov_off = off;
            moov_len = (size_t)len;
        }
        off += (off_t)len;
    }
    if (moov_off < 0)
        goto out;
    moov = malloc(moov_len);
    if (!moov || pread(fd, moov, moov_len, moov_off) != (ssize_t)moov_len) {
        result = 2;
        goto out;
    }
    char loc[64];
    size_t fresh_len;
    if (apple_location(moov, moov_len, loc, sizeof(loc)) != 0 ||
        !(fresh = tagged_moov(moov, moov_len, loc, &fresh_len)))
        goto out;
    result = 2;
    struct stat now;
    out_fd = open(path, O_RDWR | O_CLOEXEC);
    if (out_fd < 0 || fstat(out_fd, &now) < 0 || now.st_ino != st.st_ino || now.st_size != st.st_size)
        goto out;
    memcpy(fresh + 4, "free", 4);
    if (pwrite(out_fd, fresh, fresh_len, st.st_size) != (ssize_t)fresh_len || fdatasync(out_fd) < 0) {
        int err = errno;
        if (ftruncate(out_fd, st.st_size) < 0)
            perror("ftruncate");
        errno = err;
        goto out;
    }
    if (pwrite(out_fd, "moov", 4, st.st_size + 4) != 4 ||
        pwrite(out_fd, "free", 4, moov_off + 4) != 4 || fdatasync(out_fd) < 0)
        goto out;
    struct timespec t[2] = { st.st_atim, st.st_mtim };
    futimens(out_fd, t);
    result = 0;
out:
    if (result == 2)
        fprintf(stderr, "mp4loc: %s: %s\n", path, strerror(errno));
    free(moov);
    free(fresh);
    if (fd >= 0)
        close(fd);
    if (out_fd >= 0)
        close(out_fd);
    return result;
}

static int video_name(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && name[0] != '.' &&
           (!strcasecmp(name + n - 4, ".mov") || !strcasecmp(name + n - 4, ".mp4")) &&
           strncmp(name, "mp4parser", 9) != 0 && strncmp(name, "temp_input", 10) != 0;
}

/* Android's media database may have read the file before the tag was there: have it read again. */
static void rescan(const char *path)
{
    char shared[4096];
    if (!strncmp(path, "/data/media/", 12))
        snprintf(shared, sizeof(shared), "/storage/emulated/%s", path + 12);
    else
        snprintf(shared, sizeof(shared), "%s", path);
    char *argv[] = { "/system/bin/content", "call", "--uri", "content://media/", "--method",
                     "scan_file", "--arg", shared, NULL };
    posix_spawn_file_actions_t io;
    posix_spawn_file_actions_init(&io);
    for (int fd = 0; fd <= 2; fd++)       /* system_server refuses a log file handed to it */
        posix_spawn_file_actions_addopen(&io, fd, "/dev/null", O_RDWR, 0);
    pid_t pid;
    if (posix_spawn(&pid, argv[0], &io, NULL, argv, environ) == 0)
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR)
            ;
    posix_spawn_file_actions_destroy(&io);
}

static int watch(const char *dir)
{
    for (;;) {
        int in = inotify_init1(IN_CLOEXEC);
        if (in < 0)
            return 2;
        if (inotify_add_watch(in, dir,
                              IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE_SELF | IN_MOVE_SELF) < 0) {
            close(in);
            sleep(60);                   /* nothing received yet: the folder does not exist */
            continue;
        }
        int gone = 0;
        while (!gone) {
            char ev[8192] __attribute__((aligned(__alignof__(struct inotify_event))));
            ssize_t n = read(in, ev, sizeof(ev));
            if (n <= 0) {
                if (n < 0 && errno == EINTR)
                    continue;
                break;
            }
            for (char *p = ev; p < ev + n;) {
                struct inotify_event *e = (struct inotify_event *)p;
                p += sizeof(*e) + e->len;
                if (e->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED))
                    gone = 1;
                if (!e->len || !(e->mask & (IN_CLOSE_WRITE | IN_MOVED_TO)) || !video_name(e->name) ||
                    access(OFF_FILE, F_OK) == 0)
                    continue;
                char path[4096];
                snprintf(path, sizeof(path), "%s/%s", dir, e->name);
                if (tag_file(path) == 0) {
                    printf("location tag added: %s\n", e->name);
                    fflush(stdout);
                    rescan(path);
                }
            }
        }
        close(in);
        sleep(1);
    }
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "-w"))
        return watch(argv[2]);
    if (argc < 2) {
        fprintf(stderr, "usage: mp4loc FILE... | mp4loc -w DIR\n");
        return 2;
    }
    int worst = 0;
    for (int i = 1; i < argc; i++) {
        int r = tag_file(argv[i]);
        printf("%s: %s\n", argv[i], r == 0 ? "tagged" : r == 1 ? "nothing to do" : "error");
        if (r > worst)
            worst = r;
    }
    return worst;
}
