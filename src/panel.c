/* panel.c - directory panels: loading, sorting, marking and drawing */
#include "mmc.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/statvfs.h>
#ifdef __linux__
#include <sys/sysmacros.h> /* major/minor; elsewhere in <sys/types.h> */
#endif
#include <unistd.h>

int g_show_hidden = 1;
int g_dirs_first = 1;

static void free_entries(panel_t *p)
{
    for (int i = 0; i < p->n; i++) free(p->e[i].name);
    p->n = 0;
}

void panel_free(panel_t *p)
{
    free_entries(p);
    free(p->e);
    free(p->filter);
    p->e = NULL;
    p->cap = 0;
    p->filter = NULL;
}

static fentry_t *add_entry(panel_t *p)
{
    if (p->n == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 128;
        p->e = xrealloc(p->e, (size_t)p->cap * sizeof *p->e);
    }
    fentry_t *e = &p->e[p->n++];
    memset(e, 0, sizeof *e);
    e->dirsize = -1;
    return e;
}

static const char *ext_of(const char *name)
{
    const char *d = strrchr(name, '.');
    return (d && d != name) ? d + 1 : "";
}

static int g_sort_mode, g_sort_rev;

static int cmp_entries(const void *a, const void *b)
{
    const fentry_t *x = a, *y = b;
    int xu = !strcmp(x->name, ".."), yu = !strcmp(y->name, "..");
    if (xu != yu) return yu - xu;
    if (g_dirs_first && x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    int r = 0;
    switch (g_sort_mode) {
    case SORT_EXT:
        r = strcasecmp(ext_of(x->name), ext_of(y->name));
        break;
    case SORT_SIZE:
        r = x->st.st_size < y->st.st_size ? 1 : x->st.st_size > y->st.st_size ? -1 : 0;
        break;
    case SORT_MTIME:
        r = x->st.st_mtime < y->st.st_mtime ? 1 : x->st.st_mtime > y->st.st_mtime ? -1 : 0;
        break;
    default:
        break;
    }
    if (r == 0) {
        r = strcasecmp(x->name, y->name);
        if (r == 0) r = strcmp(x->name, y->name);
    }
    return g_sort_rev ? -r : r;
}

void panel_sort(panel_t *p)
{
    if (p->sort == SORT_NONE || p->n < 2) return;
    g_sort_mode = p->sort;
    g_sort_rev = p->reverse;
    qsort(p->e, (size_t)p->n, sizeof *p->e, cmp_entries);
}

void panel_recount(panel_t *p)
{
    p->nmarked = 0;
    p->marked_bytes = 0;
    for (int i = 0; i < p->n; i++)
        if (p->e[i].marked) {
            p->nmarked++;
            if (p->e[i].is_dir && p->e[i].dirsize >= 0) p->marked_bytes += (unsigned long long)p->e[i].dirsize;
            else if (!p->e[i].is_dir) p->marked_bytes += (unsigned long long)p->e[i].st.st_size;
        }
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int panel_load(panel_t *p, const char *dir, const char *select_name)
{
    DIR *d = opendir(dir);
    if (!d) {
        snprintf(p->err, sizeof p->err, "%s", strerror(errno));
        return -1;
    }
    p->err[0] = 0;
    if (dir != p->cwd) snprintf(p->cwd, sizeof p->cwd, "%s", dir);
    free_entries(p);
    int dfd = dirfd(d);
    if (strcmp(p->cwd, "/") != 0) {
        fentry_t *e = add_entry(p);
        e->name = xstrdup("..");
        if (fstatat(dfd, "..", &e->st, 0) != 0) e->st.st_mode = S_IFDIR | 0755;
        e->tmode = e->st.st_mode;
        e->is_dir = 1;
    }
    struct dirent *de;
    errno = 0;
    while ((de = readdir(d)) != NULL) {
        const char *n = de->d_name;
        if (n[0] == '.' && (n[1] == 0 || (n[1] == '.' && n[2] == 0))) continue;
        if (n[0] == '.' && !g_show_hidden) continue;
        fentry_t *e = add_entry(p);
        e->name = xstrdup(n);
        if (fstatat(dfd, n, &e->st, AT_SYMLINK_NOFOLLOW) != 0) {
            memset(&e->st, 0, sizeof e->st);
            e->st.st_mode = S_IFREG;
        }
        e->tmode = e->st.st_mode;
        if (S_ISLNK(e->st.st_mode)) {
            struct stat ts;
            e->tmode = fstatat(dfd, n, &ts, 0) == 0 ? ts.st_mode : 0;
        }
        e->is_dir = S_ISDIR(e->tmode) ? 1 : 0;
        if (p->filter && !e->is_dir && fnmatch(p->filter, n, FNM_PERIOD) != 0) {
            free(e->name);
            p->n--;
        }
    }
    closedir(d);
    panel_sort(p);
    p->cur = 0;
    p->top = 0;
    p->nmarked = 0;
    p->marked_bytes = 0;
    if (select_name) panel_select_name(p, select_name);
    return 0;
}

void panel_reload(panel_t *p)
{
    char *curname = NULL;
    int oldcur = p->cur, oldtop = p->top;
    if (p->n > 0 && p->cur < p->n) curname = xstrdup(p->e[p->cur].name);
    char **marked = NULL;
    int nm = 0;
    if (p->nmarked) {
        marked = xmalloc((size_t)p->nmarked * sizeof *marked);
        for (int i = 0; i < p->n && nm < p->nmarked; i++)
            if (p->e[i].marked) marked[nm++] = xstrdup(p->e[i].name);
        qsort(marked, (size_t)nm, sizeof *marked, cmp_str);
    }
    /* the directory may have vanished: climb until one loads */
    while (panel_load(p, p->cwd, NULL) != 0 && strcmp(p->cwd, "/") != 0) path_parent(p->cwd);
    for (int i = 0; i < p->n && nm; i++) {
        const char *key = p->e[i].name;
        if (bsearch(&key, marked, (size_t)nm, sizeof *marked, cmp_str)) p->e[i].marked = 1;
    }
    panel_recount(p);
    int found = 0;
    if (curname) {
        for (int i = 0; i < p->n; i++)
            if (!strcmp(p->e[i].name, curname)) { p->cur = i; found = 1; break; }
    }
    if (!found) p->cur = MIN(oldcur, p->n - 1);
    if (p->cur < 0) p->cur = 0;
    p->top = oldtop;
    panel_set_cur(p, p->cur);
    for (int i = 0; i < nm; i++) free(marked[i]);
    free(marked);
    free(curname);
}

int panel_rows(const panel_t *p)
{
    return MAX(1, p->h - 5);
}

int panel_cols(const panel_t *p)
{
    return p->view == VIEW_BRIEF ? 2 : 1;
}

void panel_set_cur(panel_t *p, int idx)
{
    if (p->n == 0) { p->cur = p->top = 0; return; }
    if (idx < 0) idx = 0;
    if (idx >= p->n) idx = p->n - 1;
    p->cur = idx;
    int page = panel_rows(p) * panel_cols(p);
    if (p->cur < p->top) p->top = p->cur;
    if (p->cur >= p->top + page) p->top = p->cur - page + 1;
    if (p->top > MAX(0, p->n - page)) p->top = MAX(0, p->n - page);
    if (p->top < 0) p->top = 0;
}

void panel_move(panel_t *p, int delta)
{
    panel_set_cur(p, p->cur + delta);
}

void panel_select_name(panel_t *p, const char *name)
{
    for (int i = 0; i < p->n; i++)
        if (!strcmp(p->e[i].name, name)) {
            panel_set_cur(p, i);
            return;
        }
}

fentry_t *panel_current(panel_t *p)
{
    if (p->n == 0 || p->cur >= p->n) return NULL;
    return &p->e[p->cur];
}

void panel_toggle_mark(panel_t *p, int idx)
{
    if (idx < 0 || idx >= p->n || !strcmp(p->e[idx].name, "..")) return;
    p->e[idx].marked ^= 1;
    panel_recount(p);
}

void panel_mark_glob(panel_t *p, const char *glob, int mark)
{
    int files_only = 0;
    /* mc convention: a pattern ending in '/' matches directories */
    char pat[512];
    snprintf(pat, sizeof pat, "%s", glob);
    size_t l = strlen(pat);
    int dirs = l > 1 && pat[l - 1] == '/';
    if (dirs) pat[l - 1] = 0;
    else files_only = 1;
    for (int i = 0; i < p->n; i++) {
        fentry_t *e = &p->e[i];
        if (!strcmp(e->name, "..")) continue;
        if (files_only && e->is_dir) continue;
        if (dirs && !e->is_dir) continue;
        if (fnmatch(pat, e->name, 0) == 0) e->marked = (unsigned char)mark;
    }
    panel_recount(p);
}

void panel_invert_marks(panel_t *p)
{
    for (int i = 0; i < p->n; i++)
        if (strcmp(p->e[i].name, "..") && !p->e[i].is_dir) p->e[i].marked ^= 1;
    panel_recount(p);
}

char panel_type_char(const fentry_t *e)
{
    mode_t m = e->st.st_mode;
    if (S_ISLNK(m)) {
        if (e->tmode == 0) return '!';
        return S_ISDIR(e->tmode) ? '~' : '@';
    }
    if (S_ISDIR(m)) return '/';
    if (S_ISFIFO(m)) return '|';
    if (S_ISSOCK(m)) return '=';
    if (S_ISCHR(m)) return '-';
    if (S_ISBLK(m)) return '+';
    if (m & (S_IXUSR | S_IXGRP | S_IXOTH)) return '*';
    return ' ';
}

int panel_entry_color(const fentry_t *e)
{
    mode_t m = e->st.st_mode;
    if (e->marked) return C_PANEL_MARKED;
    if (S_ISLNK(m)) return e->tmode == 0 ? C_PANEL_STALE : (S_ISDIR(e->tmode) ? C_PANEL_DIR : C_PANEL_LINK);
    if (S_ISDIR(m)) return C_PANEL_DIR;
    if (S_ISFIFO(m) || S_ISSOCK(m) || S_ISCHR(m) || S_ISBLK(m)) return C_PANEL_SPECIAL;
    if (m & (S_IXUSR | S_IXGRP | S_IXOTH)) return C_PANEL_EXE;
    return C_PANEL;
}

static void size_col(const fentry_t *e, char *buf, size_t bufsz, int w)
{
    if (!strcmp(e->name, "..")) snprintf(buf, bufsz, "UP--DIR");
    else if (e->is_dir && e->dirsize < 0) snprintf(buf, bufsz, S_ISLNK(e->st.st_mode) ? "<LINK>" : "<DIR>");
    else if (S_ISCHR(e->st.st_mode) || S_ISBLK(e->st.st_mode))
        snprintf(buf, bufsz, "%u,%u", major(e->st.st_rdev), minor(e->st.st_rdev));
    else fmt_size(buf, bufsz, (unsigned long long)(e->is_dir ? e->dirsize : e->st.st_size), w);
}

static void draw_name(int y, int x, int w, int color, const fentry_t *e)
{
    char t[2] = {panel_type_char(e), 0};
    scr_put(y, x, 1, color, t);
    int used = scr_put(y, x + 1, w - 1, color, e->name);
    /* mark truncation like mc does */
    if (used == w - 1 && str_width(e->name) > w - 1 && w > 2) scr_putc(y, x + w - 1, C_PANEL_HEADER, '~');
}

/* column title with an arrow on the sort column: down = ascending, up = reversed */
static void header_label(char *out, size_t outsz, const char *base, const panel_t *p, int sorted)
{
    if (!sorted) { snprintf(out, outsz, "%s", base); return; }
    const char *arrow = g_utf8 ? (p->reverse ? "\u2191" : "\u2193") : (p->reverse ? "^" : "v");
    snprintf(out, outsz, "%s%s", base, arrow);
}

static void draw_vsep(int y, int x, int color)
{
    scr_putc(y, x, color, box_ch(BX_V));
}

int panel_hit(panel_t *p, int my, int mx)
{
    int rows = panel_rows(p);
    if (my < p->y + 2 || my >= p->y + 2 + rows || mx <= p->x || mx >= p->x + p->w - 1) return -1;
    int r = my - p->y - 2, col = 0;
    if (p->view == VIEW_BRIEF) {
        int cw = (p->w - 2) / 2;
        col = (mx - p->x - 1) >= cw ? 1 : 0;
    }
    int idx = p->top + col * rows + r;
    return idx < p->n ? idx : -1;
}

void panel_draw(panel_t *p, int active)
{
    int x = p->x, y = p->y, w = p->w, h = p->h;
    int iw = w - 2;
    for (int i = 0; i < h; i++) scr_fill(y + i, x, w, ' ', C_PANEL);
    scr_box(y, x, h, w, C_PANEL, 1);
    int rows = panel_rows(p);

    /* column layout */
    int sizew = 7, timew = 12, permw = 10, userw = 8;
    int show_time = iw >= 34;
    int namew;
    if (p->view == VIEW_LONG) namew = iw - permw - userw - sizew - (show_time ? timew + 1 : 0) - 3;
    else namew = iw - sizew - 1 - (show_time ? timew + 1 : 0);
    if (namew < 4) { show_time = 0; namew = iw - sizew - 1; }

    /* header */
    int hy = y + 1;
    if (p->view == VIEW_BRIEF) {
        int cw = iw / 2;
        scr_put(hy, x + 1 + (cw - 4) / 2, 4, C_PANEL_HEADER, "Name");
        scr_put(hy, x + 1 + cw + (iw - cw - 4) / 2, 4, C_PANEL_HEADER, "Name");
        for (int r = 0; r < rows + 1; r++) draw_vsep(hy + r, x + 1 + cw, C_PANEL);
    } else {
        int cx = x + 1;
        if (p->view == VIEW_LONG) {
            scr_put(hy, cx, permw, C_PANEL_HEADER, "Perm");
            cx += permw;
            draw_vsep(hy, cx++, C_PANEL);
            scr_put(hy, cx, userw, C_PANEL_HEADER, "Owner");
            cx += userw;
            draw_vsep(hy, cx++, C_PANEL);
        }
        char hdr[32];
        header_label(hdr, sizeof hdr, p->sort == SORT_EXT ? "Name(ext)" : "Name", p,
                     p->sort == SORT_NAME || p->sort == SORT_EXT);
        int nx = p->view == VIEW_LONG ? cx : cx + (namew - str_width(hdr)) / 2;
        scr_put(hy, nx, namew, C_PANEL_HEADER, hdr);
        cx += namew;
        draw_vsep(hy, cx++, C_PANEL);
        header_label(hdr, sizeof hdr, "Size", p, p->sort == SORT_SIZE);
        scr_put(hy, cx + (sizew - str_width(hdr)) / 2, sizew, C_PANEL_HEADER, hdr);
        cx += sizew;
        if (show_time) {
            draw_vsep(hy, cx++, C_PANEL);
            header_label(hdr, sizeof hdr, "Modify time", p, p->sort == SORT_MTIME);
            scr_put(hy, cx + (timew - str_width(hdr)) / 2, timew, C_PANEL_HEADER, hdr);
        }
    }

    /* entries */
    for (int r = 0; r < rows; r++) {
        int ry = y + 2 + r;
        if (p->view == VIEW_BRIEF) {
            int cw = iw / 2;
            for (int c = 0; c < 2; c++) {
                int idx = p->top + c * rows + r;
                int cx = x + 1 + (c ? cw + 1 : 0), cwid = c ? iw - cw - 1 : cw;
                if (idx >= p->n) continue;
                fentry_t *e = &p->e[idx];
                int sel = active && idx == p->cur;
                int col = sel ? (e->marked ? C_CURSOR_MARKED : C_CURSOR) : panel_entry_color(e);
                scr_fill(ry, cx, cwid, ' ', col);
                draw_name(ry, cx, cwid, col, e);
            }
            continue;
        }
        int idx = p->top + r;
        int cx = x + 1;
        if (idx >= p->n) {
            /* keep the column separators going down */
            if (p->view == VIEW_LONG) {
                draw_vsep(ry, cx + permw, C_PANEL);
                draw_vsep(ry, cx + permw + 1 + userw, C_PANEL);
                cx += permw + userw + 2;
            }
            draw_vsep(ry, cx + namew, C_PANEL);
            if (show_time) draw_vsep(ry, cx + namew + 1 + sizew, C_PANEL);
            continue;
        }
        fentry_t *e = &p->e[idx];
        int sel = active && idx == p->cur;
        int col = sel ? (e->marked ? C_CURSOR_MARKED : C_CURSOR) : panel_entry_color(e);
        int sepc = sel ? col : C_PANEL;
        scr_fill(ry, x + 1, iw, ' ', col);
        if (p->view == VIEW_LONG) {
            char m[12];
            fmt_mode(m, e->st.st_mode);
            scr_put(ry, cx, permw, col, m);
            cx += permw;
            draw_vsep(ry, cx++, sepc);
            scr_put(ry, cx, userw, col, user_name(e->st.st_uid));
            cx += userw;
            draw_vsep(ry, cx++, sepc);
        }
        draw_name(ry, cx, namew, col, e);
        cx += namew;
        draw_vsep(ry, cx++, sepc);
        char sz[32];
        size_col(e, sz, sizeof sz, sizew);
        int sl = (int)strlen(sz);
        scr_put(ry, cx + MAX(0, sizew - sl), sizew, col, sz);
        cx += sizew;
        if (show_time) {
            draw_vsep(ry, cx++, sepc);
            char tb[32];
            fmt_time(tb, sizeof tb, e->st.st_mtime);
            scr_put(ry, cx, timew, col, tb);
        }
    }

    /* separator and mini status */
    int sy = y + h - 3;
    scr_putc(sy, x, C_PANEL, box_ch(BX_DV_HR));
    scr_hline(sy, x + 1, iw, C_PANEL, 0);
    scr_putc(sy, x + w - 1, C_PANEL, box_ch(BX_DV_HL));
    uint32_t tee = g_utf8 ? 0x2534 : '+';
    if (p->view == VIEW_BRIEF) scr_putc(sy, x + 1 + iw / 2, C_PANEL, tee);
    else {
        int cx = x + 1;
        if (p->view == VIEW_LONG) {
            scr_putc(sy, cx + permw, C_PANEL, tee);
            scr_putc(sy, cx + permw + 1 + userw, C_PANEL, tee);
            cx += permw + userw + 2;
        }
        cx += namew;
        scr_putc(sy, cx, C_PANEL, tee);
        if (show_time) scr_putc(sy, cx + 1 + sizew, C_PANEL, tee);
    }
    fentry_t *e = panel_current(p);
    if (p->err[0]) {
        scr_put(sy + 1, x + 1, iw, C_PANEL_STALE, p->err);
    } else if (e) {
        char info[64], m[12];
        fmt_mode(m, e->st.st_mode);
        if (S_ISLNK(e->st.st_mode)) {
            char target[PATH_MAX], full[PATH_MAX];
            path_join(full, sizeof full, p->cwd, e->name);
            ssize_t n = readlink(full, target, sizeof target - 1);
            target[n > 0 ? n : 0] = 0;
            char *s = xasprintf("-> %s", target);
            int tw = MIN(str_width(s), iw / 2);
            scr_put(sy + 1, x + 1, iw - tw - 1, C_PANEL, e->name);
            scr_put(sy + 1, x + 1 + iw - tw, tw, C_PANEL, s);
            free(s);
        } else {
            char sz[32];
            size_col(e, sz, sizeof sz, 12);
            snprintf(info, sizeof info, "%s %s", sz, m);
            int tw = (int)strlen(info);
            if (tw < iw / 2) {
                scr_put(sy + 1, x + 1, iw - tw - 1, C_PANEL, e->name);
                scr_put(sy + 1, x + 1 + iw - tw, tw, C_PANEL, info);
            } else {
                scr_put(sy + 1, x + 1, iw, C_PANEL, e->name);
            }
        }
    }

    /* title: current directory */
    char disp[PATH_MAX + 8];
    path_tilde(disp, sizeof disp, p->cwd);
    if (p->filter) {
        size_t l = strlen(disp);
        snprintf(disp + l, sizeof disp - l, " [%s]", p->filter);
    }
    int maxt = iw - 6;
    const char *t = disp;
    int tw = str_width(t);
    char cut[PATH_MAX + 16];
    if (tw > maxt) {
        /* keep the tail of the path */
        while (*t && str_width(t) > maxt - 3) do t++; while (((unsigned char)*t & 0xC0) == 0x80);
        snprintf(cut, sizeof cut, "...%s", t);
        t = cut;
        tw = str_width(t);
    }
    int tx = x + (w - tw - 2) / 2;
    int tc = active ? C_PANEL_TITLE_ACTIVE : C_PANEL;
    scr_putc(y, tx, tc, ' ');
    scr_put(y, tx + 1, tw, tc, t);
    scr_putc(y, tx + 1 + tw, tc, ' ');
    /* bottom: marked summary or free space */
    char foot[96];
    foot[0] = 0;
    if (p->nmarked) {
        char b[32];
        fmt_size_human(b, sizeof b, p->marked_bytes);
        snprintf(foot, sizeof foot, " %s in %d file%s ", b, p->nmarked, p->nmarked == 1 ? "" : "s");
        int fw = (int)strlen(foot);
        scr_put(y + h - 3, x + (w - fw) / 2, fw, C_PANEL_MARKED, foot);
    }
    struct statvfs sv;
    if (statvfs(p->cwd, &sv) == 0 && sv.f_blocks) {
        char fr[32], tot[32];
        unsigned long long fb = (unsigned long long)sv.f_bavail * sv.f_frsize;
        unsigned long long tb2 = (unsigned long long)sv.f_blocks * sv.f_frsize;
        fmt_size(fr, sizeof fr, fb, 5);
        fmt_size(tot, sizeof tot, tb2, 5);
        snprintf(foot, sizeof foot, " %s/%s (%d%%) ", fr, tot, (int)(fb * 100 / tb2));
        int fw = (int)strlen(foot);
        if (fw < iw) scr_put(y + h - 1, x + w - fw - 2, fw, C_PANEL, foot);
    }
}
