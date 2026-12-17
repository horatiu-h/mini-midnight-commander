/* fileops.c - copy, move, delete, mkdir, rename, chmod, chown, symlink, directory sizes */
#include "mmc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

enum { OW_ASK, OW_ALL, OW_NONE, OW_OLDER };

typedef struct {
    progress_t pg;
    unsigned long long total, done;
    int skip_all;
    int overwrite;
    int aborted;
    int move;
    char *buf;
    size_t bufsz;
    int errors;
} opctx_t;

/* ---------------------------------------------------------------- helpers */

/* 0 skip, 1 retry, -1 abort */
static int op_error(opctx_t *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static int op_error(opctx_t *c, const char *fmt, ...)
{
    int err = errno;
    c->errors++;
    if (c->skip_all) return 0;
    char msg[PATH_MAX + 256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    size_t l = strlen(msg);
    snprintf(msg + l, sizeof msg - l, "\n%s", strerror(err));
    int r = dlg_message("Error", msg, "&Skip|Skip &all|&Retry|A&bort", 1);
    c->pg.last_draw = 0;
    switch (r) {
    case 0: return 0;
    case 1: c->skip_all = 1; return 0;
    case 2: return 1;
    default: c->aborted = 1; return -1;
    }
}

static int progress(opctx_t *c, const char *what, const char *path, unsigned long long fd, unsigned long long ft)
{
    char l1[PATH_MAX + 32];
    snprintf(l1, sizeof l1, "%s", what);
    if (progress_update(&c->pg, l1, path, c->done, c->total, fd, ft)) {
        c->aborted = 1;
        return -1;
    }
    return 0;
}

/* walk a tree adding up regular-file bytes; -1 if aborted */
static long long tree_size(const char *path, int *aborted, long long *count)
{
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    if (count) (*count)++;
    if (!S_ISDIR(st.st_mode)) return S_ISREG(st.st_mode) ? (long long)st.st_size : 0;
    DIR *d = opendir(path);
    if (!d) return 0;
    long long sum = 0;
    struct dirent *de;
    static long long last_check;
    while ((de = readdir(d)) != NULL) {
        const char *n = de->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
        long long t = now_ms();
        if (t - last_check > 100) {
            last_check = t;
            if (key_pending() && key_read(0) == KEY_ESC) *aborted = 1;
        }
        if (*aborted) break;
        char child[PATH_MAX];
        path_join(child, sizeof child, path, n);
        sum += tree_size(child, aborted, count);
    }
    closedir(d);
    return sum;
}

long long dir_total_size(const char *path, int *aborted)
{
    *aborted = 0;
    return tree_size(path, aborted, NULL);
}

static void preserve_attrs(const char *dst, const struct stat *st)
{
    if (lchown(dst, st->st_uid, st->st_gid) != 0) { /* not root: keep our ownership */ }
    if (!S_ISLNK(st->st_mode)) chmod(dst, st->st_mode & 07777);
    struct timespec ts[2] = {st->st_atim, st->st_mtim};
    utimensat(AT_FDCWD, dst, ts, AT_SYMLINK_NOFOLLOW);
}

/* returns 1 to overwrite, 0 to skip, -1 abort */
static int ask_overwrite(opctx_t *c, const char *dst, const struct stat *sst, const struct stat *dstst)
{
    switch (c->overwrite) {
    case OW_ALL: return 1;
    case OW_NONE: return 0;
    case OW_OLDER: return dstst->st_mtime < sst->st_mtime;
    default: break;
    }
    char ss[32], ds[32], st1[32], st2[32];
    fmt_size_human(ss, sizeof ss, (unsigned long long)sst->st_size);
    fmt_size_human(ds, sizeof ds, (unsigned long long)dstst->st_size);
    fmt_time(st1, sizeof st1, sst->st_mtime);
    fmt_time(st2, sizeof st2, dstst->st_mtime);
    char *msg = xasprintf("Target file already exists:\n%s\n\nNew:      %s, %s\nExisting: %s, %s\n\nOverwrite it?",
                          dst, ss, st1, ds, st2);
    int r = dlg_message("File exists", msg, "&Yes|&No|A&ll|Non&e|&Older|A&bort", 1);
    free(msg);
    c->pg.last_draw = 0;
    switch (r) {
    case 0: return 1;
    case 1: return 0;
    case 2: c->overwrite = OW_ALL; return 1;
    case 3: c->overwrite = OW_NONE; return 0;
    case 4: c->overwrite = OW_OLDER; return dstst->st_mtime < sst->st_mtime;
    default: c->aborted = 1; return -1;
    }
}

static int delete_tree(opctx_t *c, const char *path);

/* ---------------------------------------------------------------- copy */

static int copy_file_data(opctx_t *c, const char *src, const char *dst, const struct stat *st)
{
    int in, out;
    for (;;) {
        in = open(src, O_RDONLY | O_CLOEXEC);
        if (in >= 0) break;
        int r = op_error(c, "Cannot open source file\n%s", src);
        if (r <= 0) return r;
    }
    for (;;) {
        out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, (st->st_mode & 0777) | S_IWUSR);
        if (out >= 0) break;
        int r = op_error(c, "Cannot create target file\n%s", dst);
        if (r <= 0) { close(in); return r; }
    }
    unsigned long long fdone = 0, ftotal = (unsigned long long)st->st_size;
    int result = 1;
    for (;;) {
        ssize_t n = read(in, c->buf, c->bufsz);
        if (n < 0) {
            if (errno == EINTR) continue;
            int r = op_error(c, "Cannot read source file\n%s", src);
            if (r == 1) continue;
            result = r;
            break;
        }
        if (n == 0) break;
        if (write_all(out, c->buf, (size_t)n) != 0) {
            int r = op_error(c, "Cannot write target file\n%s", dst);
            result = r == 1 ? 0 : r; /* retrying a partial write is not safe: skip */
            break;
        }
        fdone += (unsigned long long)n;
        c->done += (unsigned long long)n;
        if (progress(c, c->move ? "Moving" : "Copying", src, fdone, ftotal) < 0) {
            result = -1;
            break;
        }
    }
    close(in);
    if (close(out) != 0 && result == 1) {
        int r = op_error(c, "Cannot close target file\n%s", dst);
        result = r == 1 ? 0 : r;
    }
    if (result != 1) unlink(dst); /* don't leave a partial copy behind */
    else preserve_attrs(dst, st);
    return result;
}

/* copy src to dst (recursively). Returns 1 ok, 0 skipped/partial, -1 abort */
static int copy_tree(opctx_t *c, const char *src, const char *dst)
{
    struct stat st, dstst;
    if (c->aborted) return -1;
    while (lstat(src, &st) != 0) {
        int r = op_error(c, "Cannot stat source\n%s", src);
        if (r <= 0) return r;
    }
    int exists = lstat(dst, &dstst) == 0;
    if (exists && st.st_dev == dstst.st_dev && st.st_ino == dstst.st_ino) {
        errno = EINVAL;
        op_error(c, "Source and target are the same file\n%s", src);
        return c->aborted ? -1 : 0;
    }

    if (S_ISDIR(st.st_mode)) {
        if (exists && !S_ISDIR(dstst.st_mode)) {
            errno = EEXIST;
            int r = op_error(c, "Cannot overwrite a file with a directory\n%s", dst);
            return r < 0 ? -1 : 0;
        }
        if (!exists) {
            while (mkdir(dst, (st.st_mode & 0777) | S_IRWXU) != 0) {
                int r = op_error(c, "Cannot create directory\n%s", dst);
                if (r <= 0) return r;
            }
        }
        DIR *d;
        while ((d = opendir(src)) == NULL) {
            int r = op_error(c, "Cannot read directory\n%s", src);
            if (r <= 0) return r;
        }
        int ok = 1;
        struct dirent *de;
        /* collect names first: the target may live inside the source's parent listing */
        char **names = NULL;
        int nn = 0, cap = 0;
        while ((de = readdir(d)) != NULL) {
            const char *n = de->d_name;
            if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
            if (nn == cap) {
                cap = cap ? cap * 2 : 32;
                names = xrealloc(names, (size_t)cap * sizeof *names);
            }
            names[nn++] = xstrdup(n);
        }
        closedir(d);
        for (int i = 0; i < nn; i++) {
            if (ok >= 0) {
                char s2[PATH_MAX], d2[PATH_MAX];
                path_join(s2, sizeof s2, src, names[i]);
                path_join(d2, sizeof d2, dst, names[i]);
                int r = copy_tree(c, s2, d2);
                if (r < 0) ok = -1;
                else if (r == 0) ok = 0;
            }
            free(names[i]);
        }
        free(names);
        preserve_attrs(dst, &st);
        if (ok == 1 && c->move) {
            while (rmdir(src) != 0) {
                int r = op_error(c, "Cannot remove source directory\n%s", src);
                if (r <= 0) return r;
            }
        }
        return ok;
    }

    if (exists) {
        if (S_ISDIR(dstst.st_mode)) {
            errno = EISDIR;
            int r = op_error(c, "Cannot overwrite a directory with a file\n%s", dst);
            return r < 0 ? -1 : 0;
        }
        int r = ask_overwrite(c, dst, &st, &dstst);
        if (r <= 0) {
            if (r == 0) c->done += S_ISREG(st.st_mode) ? (unsigned long long)st.st_size : 0;
            return r;
        }
        if (!S_ISREG(st.st_mode) || !S_ISREG(dstst.st_mode)) unlink(dst);
    }

    int r = 1;
    if (S_ISREG(st.st_mode)) {
        r = copy_file_data(c, src, dst, &st);
    } else if (S_ISLNK(st.st_mode)) {
        char target[PATH_MAX];
        ssize_t n = readlink(src, target, sizeof target - 1);
        if (n < 0) return op_error(c, "Cannot read symlink\n%s", src) < 0 ? -1 : 0;
        target[n] = 0;
        while (symlink(target, dst) != 0) {
            r = op_error(c, "Cannot create symlink\n%s", dst);
            if (r <= 0) return r;
        }
        preserve_attrs(dst, &st);
        r = 1;
    } else if (S_ISFIFO(st.st_mode)) {
        while (mkfifo(dst, st.st_mode & 07777) != 0) {
            r = op_error(c, "Cannot create FIFO\n%s", dst);
            if (r <= 0) return r;
        }
        preserve_attrs(dst, &st);
        r = 1;
    } else if (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode) || S_ISSOCK(st.st_mode)) {
        while (mknod(dst, st.st_mode, st.st_rdev) != 0) {
            r = op_error(c, "Cannot create special file\n%s", dst);
            if (r <= 0) return r;
        }
        preserve_attrs(dst, &st);
        r = 1;
    }
    if (r == 1 && c->move) {
        while (unlink(src) != 0) {
            int e = op_error(c, "Cannot remove source\n%s", src);
            if (e <= 0) return e;
        }
    }
    return r;
}

/* collect the names to work on: marked entries, else the current one */
static char **selection(panel_t *p, int *count)
{
    char **v;
    int n = 0;
    if (p->nmarked) {
        v = xmalloc((size_t)p->nmarked * sizeof *v);
        for (int i = 0; i < p->n; i++)
            if (p->e[i].marked) v[n++] = p->e[i].name;
    } else {
        fentry_t *e = panel_current(p);
        if (!e || !strcmp(e->name, "..")) { *count = 0; return NULL; }
        v = xmalloc(sizeof *v);
        v[n++] = e->name;
    }
    *count = n;
    return v;
}

static void describe_selection(char *out, size_t outsz, const char *verb, char **names, int n)
{
    if (n == 1) snprintf(out, outsz, "%s \"%s\" to:", verb, names[0]);
    else snprintf(out, outsz, "%s %d files/directories to:", verb, n);
}

int op_copy(panel_t *src, panel_t *dst, int move)
{
    int n;
    char **names = selection(src, &n);
    if (!n) return 0;
    char prompt[PATH_MAX + 64], initial[PATH_MAX + 2];
    describe_selection(prompt, sizeof prompt, move ? "Move" : "Copy", names, n);
    snprintf(initial, sizeof initial, "%s%s", dst->cwd, strcmp(dst->cwd, "/") ? "/" : "");
    char *answer = dlg_input(move ? "Move" : "Copy", prompt, initial);
    if (!answer) { free(names); return 0; }
    if (!*answer) { free(answer); free(names); return 0; }

    char target[PATH_MAX];
    size_t al = strlen(answer);
    int trailing_slash = al > 0 && answer[al - 1] == '/';
    if (path_normalize(target, sizeof target, src->cwd, answer) != 0) {
        dlg_error("Path too long");
        free(answer);
        free(names);
        return 0;
    }
    free(answer);
    struct stat tst;
    int target_is_dir = stat(target, &tst) == 0 && S_ISDIR(tst.st_mode);
    if (n > 1 && !target_is_dir) {
        if (trailing_slash && mkdir(target, 0777) == 0) target_is_dir = 1;
        else {
            dlg_error("Target must be an existing directory when copying several files:\n%s", target);
            free(names);
            return 0;
        }
    }

    opctx_t c;
    memset(&c, 0, sizeof c);
    c.move = move;
    c.bufsz = 1 << 20;
    c.buf = xmalloc(c.bufsz);
    progress_begin(&c.pg, move ? "Move" : "Copy");

    if (!move) {
        /* size everything up front for the total bar */
        progress_update(&c.pg, "Counting...", "", 0, 0, 0, 0);
        for (int i = 0; i < n && !c.aborted; i++) {
            char s[PATH_MAX];
            path_join(s, sizeof s, src->cwd, names[i]);
            c.total += (unsigned long long)tree_size(s, &c.aborted, NULL);
        }
    }

    for (int i = 0; i < n && !c.aborted; i++) {
        char s[PATH_MAX], d[PATH_MAX];
        path_join(s, sizeof s, src->cwd, names[i]);
        if (target_is_dir) path_join(d, sizeof d, target, names[i]);
        else snprintf(d, sizeof d, "%s", target);
        if (strcmp(s, d) == 0) {
            dlg_error("Cannot %s \"%s\" onto itself", move ? "move" : "copy", names[i]);
            continue;
        }
        if (path_is_inside(s, d)) {
            dlg_error("Cannot %s directory \"%s\" into itself", move ? "move" : "copy", names[i]);
            continue;
        }
        int r;
        if (move) {
            struct stat dst_st;
            int dexists = lstat(d, &dst_st) == 0, confirmed = 0;
            if (dexists) {
                struct stat sst;
                lstat(s, &sst);
                if (S_ISDIR(sst.st_mode) && S_ISDIR(dst_st.st_mode)) goto slow; /* merge */
                int ow = ask_overwrite(&c, d, &sst, &dst_st);
                if (ow < 0) break;
                if (ow == 0) continue;
                confirmed = 1;
            }
            if (rename(s, d) == 0) {
                r = 1;
            } else if (errno == EXDEV || errno == ENOTEMPTY || errno == EEXIST) {
            slow:
                c.total = c.done + (unsigned long long)tree_size(s, &c.aborted, NULL);
                int tmp_all = confirmed && c.overwrite == OW_ASK; /* user already said yes */
                if (tmp_all) c.overwrite = OW_ALL;
                r = copy_tree(&c, s, d);
                if (tmp_all && c.overwrite == OW_ALL) c.overwrite = OW_ASK;
            } else {
                r = op_error(&c, "Cannot move\n%s\nto\n%s", s, d);
                if (r == 1) { i--; continue; }
            }
        } else {
            r = copy_tree(&c, s, d);
        }
        if (r < 0) break;
        if (r == 1) {
            /* unmark what succeeded */
            for (int k = 0; k < src->n; k++)
                if (src->e[k].name == names[i]) src->e[k].marked = 0;
        }
    }
    progress_end(&c.pg);
    free(c.buf);
    free(names);
    panel_recount(src);
    panel_reload(src);
    panel_reload(dst);
    return 1;
}

/* ---------------------------------------------------------------- delete */

static int delete_tree(opctx_t *c, const char *path)
{
    struct stat st;
    if (c->aborted) return -1;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 1 : (op_error(c, "Cannot stat\n%s", path) < 0 ? -1 : 0);
    c->done++;
    if (progress(c, "Deleting", path, 0, 0) < 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d;
        while ((d = opendir(path)) == NULL) {
            int r = op_error(c, "Cannot read directory\n%s", path);
            if (r <= 0) return r;
        }
        char **names = NULL;
        int nn = 0, cap = 0;
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            const char *n = de->d_name;
            if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
            if (nn == cap) {
                cap = cap ? cap * 2 : 32;
                names = xrealloc(names, (size_t)cap * sizeof *names);
            }
            names[nn++] = xstrdup(n);
        }
        closedir(d);
        int ok = 1;
        for (int i = 0; i < nn; i++) {
            if (ok >= 0) {
                char child[PATH_MAX];
                path_join(child, sizeof child, path, names[i]);
                int r = delete_tree(c, child);
                if (r < 0) ok = -1;
                else if (r == 0) ok = 0;
            }
            free(names[i]);
        }
        free(names);
        if (ok != 1) return ok;
        while (rmdir(path) != 0) {
            int r = op_error(c, "Cannot remove directory\n%s", path);
            if (r <= 0) return r;
        }
        return 1;
    }
    while (unlink(path) != 0) {
        int r = op_error(c, "Cannot delete file\n%s", path);
        if (r <= 0) return r;
    }
    return 1;
}

int op_delete(panel_t *p)
{
    int n;
    char **names = selection(p, &n);
    if (!n) return 0;
    char msg[PATH_MAX + 64];
    if (n == 1) snprintf(msg, sizeof msg, "Delete \"%s\"?", names[0]);
    else snprintf(msg, sizeof msg, "Delete %d marked files/directories?", n);
    if (dlg_message("Delete", msg, "&Yes|&No", 1) != 0) { free(names); return 0; }

    opctx_t c;
    memset(&c, 0, sizeof c);
    progress_begin(&c.pg, "Delete");
    /* count entries for the progress bar */
    for (int i = 0; i < n && !c.aborted; i++) {
        char s[PATH_MAX];
        struct stat st;
        path_join(s, sizeof s, p->cwd, names[i]);
        if (lstat(s, &st) == 0 && S_ISDIR(st.st_mode)) {
            long long cnt = 0;
            tree_size(s, &c.aborted, &cnt);
            c.total += (unsigned long long)cnt;
        } else {
            c.total++;
        }
    }
    for (int i = 0; i < n && !c.aborted; i++) {
        char s[PATH_MAX];
        path_join(s, sizeof s, p->cwd, names[i]);
        if (delete_tree(&c, s) < 0) break;
    }
    free(names);
    panel_reload(p);
    return 1;
}

/* ---------------------------------------------------------------- small operations */

int op_mkdir(panel_t *p)
{
    char *name = dlg_input("Make directory", "Enter directory name:", "");
    if (!name || !*name) { free(name); return 0; }
    char full[PATH_MAX];
    if (path_normalize(full, sizeof full, p->cwd, name) != 0) {
        free(name);
        return 0;
    }
    /* mkdir -p */
    for (char *s = full + 1;; s++) {
        if (*s == '/' || *s == 0) {
            char save = *s;
            *s = 0;
            if (mkdir(full, 0777) != 0 && errno != EEXIST) {
                dlg_error("Cannot create directory\n%s\n%s", full, strerror(errno));
                free(name);
                return 0;
            }
            *s = save;
            if (!save) break;
        }
    }
    panel_reload(p);
    /* select the first new component if it is in this directory */
    char first[NAME_MAX + 1];
    snprintf(first, sizeof first, "%s", name);
    char *sl = strchr(first, '/');
    if (sl) *sl = 0;
    if (name[0] != '/' && name[0] != '~') panel_select_name(p, first);
    free(name);
    return 1;
}

int op_rename_inplace(panel_t *p)
{
    fentry_t *e = panel_current(p);
    if (!e || !strcmp(e->name, "..")) return 0;
    char *old = xstrdup(e->name);
    char prompt[PATH_MAX + 32];
    snprintf(prompt, sizeof prompt, "Rename \"%s\" to:", old);
    char *nn = dlg_input("Rename", prompt, old);
    if (!nn || !*nn || !strcmp(nn, old)) { free(nn); free(old); return 0; }
    char from[PATH_MAX], to[PATH_MAX];
    path_join(from, sizeof from, p->cwd, old);
    if (path_normalize(to, sizeof to, p->cwd, nn) == 0) {
        struct stat st;
        if (lstat(to, &st) == 0 && !dlg_confirm("Rename", "Target exists. Overwrite?")) {
            free(nn);
            free(old);
            return 0;
        }
        if (rename(from, to) != 0) dlg_error("Cannot rename\n%s\n%s", from, strerror(errno));
    }
    panel_reload(p);
    if (!strchr(nn, '/')) panel_select_name(p, nn);
    free(nn);
    free(old);
    return 1;
}

int op_chmod(panel_t *p)
{
    int n;
    char **names = selection(p, &n);
    if (!n) return 0;
    fentry_t *e = panel_current(p);
    char initial[16], m[12];
    unsigned cur = e ? (unsigned)(e->st.st_mode & 07777) : 0644;
    snprintf(initial, sizeof initial, "%04o", cur);
    fmt_mode(m, e ? e->st.st_mode : 0);
    char prompt[PATH_MAX + 96];
    if (n == 1) snprintf(prompt, sizeof prompt, "Permissions of \"%s\" (now %s), octal:", names[0], m);
    else snprintf(prompt, sizeof prompt, "Permissions for %d files, octal (e.g. 0644, 0755):", n);
    char *ans = dlg_input("Chmod", prompt, initial);
    if (!ans) { free(names); return 0; }
    char *end;
    errno = 0;
    unsigned long mode = strtoul(ans, &end, 8);
    if (errno || end == ans || *end || mode > 07777) {
        dlg_error("Invalid octal mode: %s", ans);
    } else {
        for (int i = 0; i < n; i++) {
            char s[PATH_MAX];
            path_join(s, sizeof s, p->cwd, names[i]);
            if (chmod(s, (mode_t)mode) != 0 &&
                dlg_message("Error", "Cannot chmod a file. Continue?", "&Yes|&No", 1) != 0) break;
        }
    }
    free(ans);
    free(names);
    panel_reload(p);
    return 1;
}

/* look a name up in /etc/passwd or /etc/group; numbers are accepted as is */
static long lookup_name(const char *file, const char *name)
{
    char *end;
    errno = 0;
    long v = strtol(name, &end, 10);
    if (!errno && end != name && !*end && v >= 0) return v;
    FILE *f = fopen(file, "re");
    if (!f) return -1;
    char line[1024];
    long res = -1;
    size_t nl = strlen(name);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, name, nl) == 0 && line[nl] == ':') {
            char *p = strchr(line + nl + 1, ':');
            if (p) res = strtol(p + 1, NULL, 10);
            break;
        }
    }
    fclose(f);
    return res;
}

int op_chown(panel_t *p)
{
    int n;
    char **names = selection(p, &n);
    if (!n) return 0;
    fentry_t *e = panel_current(p);
    char initial[128];
    snprintf(initial, sizeof initial, "%s:%s", user_name(e->st.st_uid), group_name(e->st.st_gid));
    char *ans = dlg_input("Chown", "New owner as user[:group]:", initial);
    if (!ans || !*ans) { free(ans); free(names); return 0; }
    char *colon = strchr(ans, ':');
    if (colon) *colon = 0;
    long uid = *ans ? lookup_name("/etc/passwd", ans) : -1;
    long gid = colon && colon[1] ? lookup_name("/etc/group", colon + 1) : -1;
    if ((*ans && uid < 0) || (colon && colon[1] && gid < 0)) {
        dlg_error("Unknown user or group");
    } else {
        for (int i = 0; i < n; i++) {
            char s[PATH_MAX];
            path_join(s, sizeof s, p->cwd, names[i]);
            if (lchown(s, (uid_t)uid, (gid_t)gid) != 0) {
                dlg_error("Cannot chown\n%s\n%s", s, strerror(errno));
                break;
            }
        }
    }
    free(ans);
    free(names);
    panel_reload(p);
    return 1;
}

int op_symlink(panel_t *src, panel_t *dst)
{
    fentry_t *e = panel_current(src);
    if (!e || !strcmp(e->name, "..")) return 0;
    char target[PATH_MAX], linkname[PATH_MAX];
    path_join(target, sizeof target, src->cwd, e->name);
    path_join(linkname, sizeof linkname, dst->cwd, e->name);
    char *t = dlg_input("Symlink", "Existing file (link target):", target);
    if (!t) return 0;
    char *l = dlg_input("Symlink", "Symbolic link name:", linkname);
    if (!l) { free(t); return 0; }
    char lfull[PATH_MAX];
    if (path_normalize(lfull, sizeof lfull, src->cwd, l) == 0 && symlink(t, lfull) != 0)
        dlg_error("Cannot create symlink\n%s\n%s", lfull, strerror(errno));
    free(t);
    free(l);
    panel_reload(src);
    panel_reload(dst);
    return 1;
}

void op_dirsize(panel_t *p)
{
    int any = 0, aborted = 0;
    for (int i = 0; i < p->n && !aborted; i++) {
        fentry_t *e = &p->e[i];
        int want = p->nmarked ? e->marked : i == p->cur;
        if (!want || !e->is_dir || !strcmp(e->name, "..")) continue;
        char s[PATH_MAX];
        path_join(s, sizeof s, p->cwd, e->name);
        progress_t pg;
        progress_begin(&pg, "Directory size");
        progress_update(&pg, "Scanning (Esc to stop)", s, 0, 0, 0, 0);
        long long sz = dir_total_size(s, &aborted);
        if (!aborted) e->dirsize = sz;
        any = 1;
    }
    if (any) panel_recount(p);
}
