/* find.c - recursive find file (glob + optional content) and directory comparison */
#include "mmc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FIND_MAX 20000

typedef struct {
    const char *glob;
    const char *content;
    size_t clen;
    char **res;
    int n, cap;
    int aborted;
    progress_t pg;
    unsigned long long scanned;
    char *buf;
} find_t;

static int file_contains(find_t *f, const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return 0;
    const size_t bs = 1 << 16;
    size_t keep = 0;
    int found = 0;
    for (;;) {
        ssize_t r = read(fd, f->buf + keep, bs);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        size_t n = keep + (size_t)r;
        if (mem_icase_find(f->buf, n, f->content, f->clen)) { found = 1; break; }
        /* keep the tail so matches across chunk borders are seen */
        keep = MIN(n, f->clen - 1);
        memmove(f->buf, f->buf + n - keep, keep);
    }
    close(fd);
    return found;
}

static void add_result(find_t *f, const char *path)
{
    if (f->n == f->cap) {
        f->cap = f->cap ? f->cap * 2 : 64;
        f->res = xrealloc(f->res, (size_t)f->cap * sizeof *f->res);
    }
    f->res[f->n++] = xstrdup(path);
}

static void walk(find_t *f, const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && !f->aborted && f->n < FIND_MAX) {
        const char *n = de->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
        char path[PATH_MAX];
        path_join(path, sizeof path, dir, n);
        struct stat st;
        if (lstat(path, &st) != 0) continue;
        f->scanned++;
        if ((f->scanned & 63) == 0) {
            char l1[64];
            snprintf(l1, sizeof l1, "Searching... %d found", f->n);
            if (progress_update(&f->pg, l1, dir, 0, 0, 0, 0)) { f->aborted = 1; break; }
        }
        if (fnmatch(f->glob, n, 0) == 0) {
            if (!f->clen) add_result(f, path);
            else if (S_ISREG(st.st_mode) && file_contains(f, path)) add_result(f, path);
        }
        if (S_ISDIR(st.st_mode)) walk(f, path);
    }
    closedir(d);
}

int find_run(const char *start, char *out_path, size_t outsz)
{
    static char *last_glob, *last_content;
    char *dir = dlg_input("Find file", "Start at:", start);
    if (!dir) return 0;
    char *glob = dlg_input("Find file", "File name (shell pattern, e.g. *.c):", last_glob ? last_glob : "*");
    if (!glob) { free(dir); return 0; }
    char *content = dlg_input("Find file", "Content (case-insensitive, empty = any):", last_content ? last_content : "");
    if (!content) { free(dir); free(glob); return 0; }
    free(last_glob);
    free(last_content);
    last_glob = xstrdup(glob);
    last_content = xstrdup(content);

    char root[PATH_MAX];
    if (path_normalize(root, sizeof root, start, dir) != 0) snprintf(root, sizeof root, "%s", start);
    find_t f;
    memset(&f, 0, sizeof f);
    f.glob = *glob ? glob : "*";
    f.content = content;
    f.clen = strlen(content);
    f.buf = xmalloc((1 << 16) + f.clen + 1);
    progress_begin(&f.pg, "Find file");
    walk(&f, root);
    free(f.buf);

    int ret = 0;
    if (f.n == 0) {
        dlg_info("Find file", "No files found.");
    } else {
        /* show paths relative to the start directory */
        const char **items = xmalloc((size_t)f.n * sizeof *items);
        size_t rl = strlen(root);
        for (int i = 0; i < f.n; i++) {
            const char *p = f.res[i];
            if (strncmp(p, root, rl) == 0) p += rl + (strcmp(root, "/") != 0);
            items[i] = p;
        }
        char title[96];
        snprintf(title, sizeof title, "%d found%s - Enter to go there", f.n,
                 f.n >= FIND_MAX ? " (limit)" : f.aborted ? " (stopped)" : "");
        int sel = dlg_list(title, items, f.n, 0);
        if (sel >= 0) {
            snprintf(out_path, outsz, "%s", f.res[sel]);
            ret = 1;
        }
        free(items);
    }
    for (int i = 0; i < f.n; i++) free(f.res[i]);
    free(f.res);
    free(dir);
    free(glob);
    free(content);
    return ret;
}

/* ---------------------------------------------------------------- compare directories */

static int cmp_ent_name(const void *a, const void *b)
{
    const fentry_t *const *x = a, *const *y = b;
    return strcmp((*x)->name, (*y)->name);
}

static void mark_differences(panel_t *a, panel_t *b)
{
    fentry_t **idx = xmalloc((size_t)(b->n ? b->n : 1) * sizeof *idx);
    for (int i = 0; i < b->n; i++) idx[i] = &b->e[i];
    qsort(idx, (size_t)b->n, sizeof *idx, cmp_ent_name);
    for (int i = 0; i < a->n; i++) {
        fentry_t *e = &a->e[i];
        e->marked = 0;
        if (e->is_dir || !strcmp(e->name, "..")) continue;
        fentry_t key, *kp = &key;
        key.name = e->name;
        fentry_t **hit = bsearch(&kp, idx, (size_t)b->n, sizeof *idx, cmp_ent_name);
        if (!hit || (*hit)->is_dir) { e->marked = 1; continue; }
        /* "quick" comparison like mc: newer or different size */
        if (e->st.st_mtime > (*hit)->st.st_mtime || e->st.st_size != (*hit)->st.st_size) {
            if (e->st.st_mtime >= (*hit)->st.st_mtime) e->marked = 1;
        }
    }
    free(idx);
    panel_recount(a);
}

void compare_dirs(panel_t *a, panel_t *b)
{
    mark_differences(a, b);
    mark_differences(b, a);
}
