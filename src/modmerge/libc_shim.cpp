// SPDX-License-Identifier: GPL-3.0-or-later
// What the static libc++ (built against musl) needs and Sony's libc does not export. musl's libc.a must not fill these:
// its locale code keeps the current locale in a thread_local that a PIE reaches at a fixed %fs offset, i.e. inside the
// game's own TLS block once this PRX is loaded after it. Everything here runs in the "C" locale, which is all the merge
// needs: the *_l functions drop the locale and call Sony's plain ones.
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <locale.h>
#include <nl_types.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <sys/stat.h>
#include <sys/types.h>

extern "C" {
int *__error(void); // libkernel
void rs_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void abort(void);

int *__errno_location(void) { return __error(); }

void __assert_fail(const char *expr, const char *file, int line, const char *func) {
    rs_log("OrbiSkate: modmerge: assertion '%s' failed at %s:%d (%s)", expr, file, line, func);
    abort();
}

// Symlinks, permissions and file times: the merge never needs them. libc++ reports the error.
static int enosys(void) {
    errno = ENOSYS;
    return -1;
}
int fchmodat(int, const char *, mode_t, int) { return enosys(); }
int utimensat(int, const char *, const struct timespec *, int) { return enosys(); }
ssize_t readlink(const char *, char *, size_t) { return enosys(); }
int symlink(const char *, const char *) { return enosys(); }
int link(const char *, const char *) { return enosys(); }
long pathconf(const char *, int) { return enosys(); }
long syscall(long, ...) { return enosys(); }

// One locale object stands for every locale libc++ asks for.
static char g_c_locale;
locale_t newlocale(int, const char *, locale_t) { return (locale_t)&g_c_locale; }
void freelocale(locale_t) {}
locale_t uselocale(locale_t) { return (locale_t)&g_c_locale; }
size_t __ctype_get_mb_cur_max(void) { return 1; }

int isdigit_l(int c, locale_t) { return isdigit(c); }
int islower_l(int c, locale_t) { return islower(c); }
int isupper_l(int c, locale_t) { return isupper(c); }
int isxdigit_l(int c, locale_t) { return isxdigit(c); }
int tolower_l(int c, locale_t) { return tolower(c); }
int toupper_l(int c, locale_t) { return toupper(c); }
int iswalpha_l(wint_t c, locale_t) { return iswalpha(c); }
int iswblank_l(wint_t c, locale_t) { return iswblank(c); }
int iswcntrl_l(wint_t c, locale_t) { return iswcntrl(c); }
int iswdigit_l(wint_t c, locale_t) { return iswdigit(c); }
int iswlower_l(wint_t c, locale_t) { return iswlower(c); }
int iswprint_l(wint_t c, locale_t) { return iswprint(c); }
int iswpunct_l(wint_t c, locale_t) { return iswpunct(c); }
int iswspace_l(wint_t c, locale_t) { return iswspace(c); }
int iswupper_l(wint_t c, locale_t) { return iswupper(c); }
int iswxdigit_l(wint_t c, locale_t) { return iswxdigit(c); }
wint_t towlower_l(wint_t c, locale_t) { return towlower(c); }
wint_t towupper_l(wint_t c, locale_t) { return towupper(c); }
int strcoll_l(const char *a, const char *b, locale_t) { return strcoll(a, b); }
size_t strxfrm_l(char *d, const char *s, size_t n, locale_t) { return strxfrm(d, s, n); }
int wcscoll_l(const wchar_t *a, const wchar_t *b, locale_t) { return wcscoll(a, b); }
size_t wcsxfrm_l(wchar_t *d, const wchar_t *s, size_t n, locale_t) { return wcsxfrm(d, s, n); }
size_t strftime_l(char *s, size_t n, const char *f, const struct tm *t, locale_t) { return strftime(s, n, f, t); }

// ponytail: wide-string codecvt fails outright; nothing in the merge converts wchar_t. Write them over mbrtowc/wcrtomb
// if a wide stream is ever needed.
size_t mbsnrtowcs(wchar_t *, const char **, size_t, size_t, mbstate_t *) {
    errno = EILSEQ;
    return (size_t)-1;
}
size_t wcsnrtombs(char *, const wchar_t **, size_t, size_t, mbstate_t *) {
    errno = EILSEQ;
    return (size_t)-1;
}

// Directories: Sony's opendir fails with EPERM in the game process (lu dans le log: "filesystem Operation not
// permitted" on /data/OrbiSkate/mods), while sceKernelOpen(O_DIRECTORY) + sceKernelGetdents work (music.c,
// park_editor.c). The records are FreeBSD dirents, the layout of the toolchain's struct dirent.
int sceKernelOpen(const char *path, int flags, int mode);
int sceKernelGetdents(int fd, char *buf, int size);
int sceKernelClose(int fd);
struct __dirstream {
    int fd, len, off;
    char buf[4096];
};
static int sce_errno(int r) { return r & 0xffff; } // SCE kernel errors are 0x80020000 + errno
DIR *opendir(const char *path) {
    int fd = sceKernelOpen(path, 0x20000 /* O_DIRECTORY */, 0);
    if (fd < 0) {
        errno = sce_errno(fd);
        return nullptr;
    }
    DIR *d = (DIR *)calloc(1, sizeof(DIR));
    if (!d) {
        sceKernelClose(fd);
        errno = ENOMEM;
        return nullptr;
    }
    d->fd = fd;
    return d;
}
struct dirent *readdir(DIR *d) {
    for (;;) {
        if (d->off + 8 <= d->len) {
            struct dirent *e = (struct dirent *)(void *)(d->buf + d->off);
            if (e->d_reclen) {
                d->off += e->d_reclen;
                if (*(const unsigned *)(const void *)e) // d_fileno (dirent.h maps the name to d_ino); 0: deleted
                    return e;
                continue;
            }
        }
        int got = sceKernelGetdents(d->fd, d->buf, sizeof d->buf);
        if (got <= 0) {
            if (got < 0)
                errno = sce_errno(got);
            return nullptr; // end: errno untouched
        }
        d->len = got;
        d->off = 0;
    }
}
int closedir(DIR *d) {
    int r = sceKernelClose(d->fd);
    free(d);
    return r < 0 ? (errno = sce_errno(r), -1) : 0;
}

// std::messages: no catalogs.
nl_catd catopen(const char *, int) { return (nl_catd)-1; }
char *catgets(nl_catd, int, int, const char *s) { return (char *)s; }
int catclose(nl_catd) { return 0; }

// Luau's base library print writes to stdout, a data import Sony's libc may not have: a null one of the PRX's own.
// features/plugins/plugins.cpp replaces print before any script runs, so that print is never called.
FILE *const stdout = nullptr;

// Luau's os.date (plugins): Sony's libc has gmtime and localtime, not the _r ones. Copied from their static result;
// ponytail: racy if another thread calls gmtime/localtime at the same moment, a lock if that ever shows.
struct tm *gmtime_r(const time_t *t, struct tm *out) {
    const struct tm *r = gmtime(t);
    return r ? (*out = *r, out) : nullptr;
}
struct tm *localtime_r(const time_t *t, struct tm *out) {
    const struct tm *r = localtime(t);
    return r ? (*out = *r, out) : nullptr;
}
}
