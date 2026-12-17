/* editor.c - internal text editor (F4): UTF-8 aware, search/replace, line cut/paste */
#include "mmc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define EDIT_MAX_SIZE (64u << 20)
#define TABW 8

typedef struct {
    char *s;
    int len, cap;
} line_t;

typedef struct {
    const char *path;
    line_t *l;
    int n, cap;
    int cy, cx;      /* cursor line / byte offset */
    int want;        /* wanted display column for vertical moves */
    int top, left;
    int modified;
    int final_nl;
    char *search, *replace;
    char **clip;     /* cut lines */
    int nclip;
    int last_was_cut;
    char msg[128];
} editor_t;

static editor_t *cur_ed;

/* ---------------------------------------------------------------- buffer primitives */

static void line_reserve(line_t *ln, int need)
{
    if (need + 1 <= ln->cap) return;
    int nc = ln->cap ? ln->cap : 16;
    while (nc < need + 1) nc *= 2;
    ln->s = xrealloc(ln->s, (size_t)nc);
    ln->cap = nc;
}

static void line_set(line_t *ln, const char *s, int n)
{
    ln->s = NULL;
    ln->cap = 0;
    line_reserve(ln, n);
    if (n) memcpy(ln->s, s, (size_t)n);
    ln->len = n;
    ln->s[n] = 0;
}

static void insert_lines(editor_t *e, int at, int count)
{
    if (e->n + count > e->cap) {
        while (e->n + count > e->cap) e->cap = e->cap ? e->cap * 2 : 256;
        e->l = xrealloc(e->l, (size_t)e->cap * sizeof *e->l);
    }
    memmove(&e->l[at + count], &e->l[at], (size_t)(e->n - at) * sizeof *e->l);
    for (int i = 0; i < count; i++) line_set(&e->l[at + i], "", 0);
    e->n += count;
}

static void delete_line(editor_t *e, int at)
{
    free(e->l[at].s);
    memmove(&e->l[at], &e->l[at + 1], (size_t)(e->n - at - 1) * sizeof *e->l);
    e->n--;
    if (e->n == 0) insert_lines(e, 0, 1);
}

static void line_insert(line_t *ln, int pos, const char *s, int n)
{
    line_reserve(ln, ln->len + n);
    memmove(ln->s + pos + n, ln->s + pos, (size_t)(ln->len - pos + 1));
    memcpy(ln->s + pos, s, (size_t)n);
    ln->len += n;
}

static void line_erase(line_t *ln, int pos, int n)
{
    memmove(ln->s + pos, ln->s + pos + n, (size_t)(ln->len - pos - n + 1));
    ln->len -= n;
}

/* display column of byte offset off in line */
static int col_of(const line_t *ln, int off)
{
    int col = 0, p = 0;
    while (p < off && p < ln->len) {
        unsigned char c = (unsigned char)ln->s[p];
        if (c == '\t') { col += TABW - col % TABW; p++; continue; }
        uint32_t cp;
        int k = utf8_decode(ln->s + p, (size_t)(ln->len - p), &cp);
        col += (cp < 32 || cp == 127) ? 1 : (cp_width(cp) ? cp_width(cp) : 0);
        p += k;
    }
    return col;
}

/* byte offset closest to display column col */
static int off_of(const line_t *ln, int col)
{
    int c = 0, p = 0;
    while (p < ln->len) {
        unsigned char ch = (unsigned char)ln->s[p];
        int w, k = 1;
        if (ch == '\t') w = TABW - c % TABW;
        else {
            uint32_t cp;
            k = utf8_decode(ln->s + p, (size_t)(ln->len - p), &cp);
            w = (cp < 32 || cp == 127) ? 1 : cp_width(cp);
        }
        if (c + w > col) break;
        c += w;
        p += k;
    }
    return p;
}

static int load(editor_t *e, const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    e->final_nl = 1;
    if (fd < 0) {
        if (errno == ENOENT) { insert_lines(e, 0, 1); return 0; } /* new file */
        dlg_error("Cannot open\n%s\n%s", path, strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        dlg_error("Not a regular file:\n%s", path);
        return -1;
    }
    if ((unsigned long long)st.st_size > EDIT_MAX_SIZE) {
        close(fd);
        dlg_error("File too large for the editor (limit %u MiB):\n%s", EDIT_MAX_SIZE >> 20, path);
        return -1;
    }
    size_t cap = (size_t)st.st_size + 1, n = 0;
    char *buf = xmalloc(cap);
    for (;;) {
        if (n == cap) { cap *= 2; buf = xrealloc(buf, cap); }
        ssize_t r = read(fd, buf + n, cap - n);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            dlg_error("Cannot read\n%s\n%s", path, strerror(errno));
            close(fd);
            free(buf);
            return -1;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    e->final_nl = n == 0 || buf[n - 1] == '\n';
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || buf[i] == '\n') {
            if (i == n && start == n && n > 0 && e->final_nl) break;
            insert_lines(e, e->n, 1);
            free(e->l[e->n - 1].s);
            line_set(&e->l[e->n - 1], buf + start, (int)(i - start));
            start = i + 1;
        }
    }
    if (e->n == 0) insert_lines(e, 0, 1);
    free(buf);
    return 0;
}

static int save(editor_t *e)
{
    int fd = open(e->path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    if (fd < 0) {
        dlg_error("Cannot save\n%s\n%s", e->path, strerror(errno));
        return -1;
    }
    strbuf_t b = {0};
    int ok = 1;
    for (int i = 0; i < e->n && ok; i++) {
        sb_add(&b, e->l[i].s, (size_t)e->l[i].len);
        int last = i == e->n - 1;
        if (!last || (e->final_nl && !(e->n == 1 && e->l[0].len == 0))) sb_addc(&b, '\n');
        if (b.len > (1u << 20) || last) {
            if (b.len && write_all(fd, b.s, b.len) != 0) ok = 0;
            b.len = 0;
        }
    }
    sb_free(&b);
    if (close(fd) != 0) ok = 0;
    if (!ok) {
        dlg_error("Error writing\n%s\n%s", e->path, strerror(errno));
        return -1;
    }
    e->modified = 0;
    snprintf(e->msg, sizeof e->msg, "Saved");
    return 0;
}

/* ---------------------------------------------------------------- drawing */

static int text_rows(void) { return ROWS - 2; }

static void scroll_to_cursor(editor_t *e)
{
    int rows = text_rows();
    if (e->cy < e->top) e->top = e->cy;
    if (e->cy >= e->top + rows) e->top = e->cy - rows + 1;
    int col = col_of(&e->l[e->cy], e->cx);
    if (col < e->left) e->left = MAX(0, col - COLS / 4);
    if (col >= e->left + COLS - 1) e->left = col - COLS + COLS / 4;
    if (e->left < 0) e->left = 0;
}

static void draw_line(editor_t *e, int idx, int y)
{
    scr_fill(y, 0, COLS, ' ', C_EDIT);
    if (idx >= e->n) return;
    const line_t *ln = &e->l[idx];
    int col = 0, p = 0;
    /* highlight the match that ends at the cursor (left there by search) */
    int hl_from = -1, hl_to = -1;
    size_t sl = e->search ? strlen(e->search) : 0;
    if (sl && idx == e->cy && e->cx >= (int)sl &&
        mem_icase_find(ln->s + e->cx - sl, sl, e->search, sl) == ln->s + e->cx - sl) {
        hl_from = e->cx - (int)sl;
        hl_to = e->cx;
    }
    while (p < ln->len) {
        unsigned char c = (unsigned char)ln->s[p];
        int found = p >= hl_from && p < hl_to;
        if (c == '\t') {
            int w = TABW - col % TABW;
            col += w;
            p++;
            continue;
        }
        uint32_t cp;
        int k = utf8_decode(ln->s + p, (size_t)(ln->len - p), &cp);
        int color = found ? C_EDIT_FOUND : C_EDIT;
        int w;
        if (cp < 32 || cp == 127 || (cp == 0xFFFD && k == 1)) {
            w = 1;
            if (col >= e->left && col - e->left < COLS) scr_putc(y, col - e->left, C_EDIT_CTRL, cp == 0xFFFD ? '?' : (cp == 127 ? '?' : cp + '@'));
        } else {
            w = cp_width(cp);
            if (w && col >= e->left && col + w - e->left <= COLS) {
                char u[4];
                scr_putn(y, col - e->left, w, color, u, (size_t)utf8_encode(cp, u));
            }
        }
        col += w;
        p += k;
        if (col - e->left >= COLS) break;
    }
}

static void draw(editor_t *e)
{
    int rows = text_rows();
    scr_fill(0, 0, COLS, ' ', C_EDIT_STATUS);
    char st[128];
    snprintf(st, sizeof st, " %s Ln %d/%d Col %d ", e->modified ? "[*]" : "   ", e->cy + 1, e->n,
             col_of(&e->l[e->cy], e->cx) + 1);
    int sw = (int)strlen(st);
    if (e->msg[0]) {
        int mw = (int)strlen(e->msg);
        scr_put(0, MAX(0, COLS - sw - mw - 2), mw, C_EDIT_STATUS, e->msg);
    }
    scr_put(0, 0, MAX(0, COLS - sw - (int)strlen(e->msg) - 3), C_EDIT_STATUS, e->path);
    scr_put(0, COLS - sw, sw, C_EDIT_STATUS, st);
    for (int r = 0; r < rows; r++) draw_line(e, e->top + r, 1 + r);
    static const char *const keys[10] = {"Help", "Save", "", "Replac", "", "", "Search", "DelLn", "", "Quit"};
    draw_keybar(keys);
    scr_cursor(1 + e->cy - e->top, col_of(&e->l[e->cy], e->cx) - e->left);
}

static void editor_bg(void)
{
    if (cur_ed) draw(cur_ed);
}

/* ---------------------------------------------------------------- editing */

static void set_cx_from_want(editor_t *e)
{
    e->cx = off_of(&e->l[e->cy], e->want);
}

static void insert_text(editor_t *e, const char *s, int n)
{
    line_insert(&e->l[e->cy], e->cx, s, n);
    e->cx += n;
    e->want = col_of(&e->l[e->cy], e->cx);
    e->modified = 1;
}

static void newline(editor_t *e)
{
    line_t *ln = &e->l[e->cy];
    int rest = ln->len - e->cx;
    insert_lines(e, e->cy + 1, 1);
    ln = &e->l[e->cy]; /* realloc may have moved it */
    line_insert(&e->l[e->cy + 1], 0, ln->s + e->cx, rest);
    ln->len = e->cx;
    ln->s[ln->len] = 0;
    e->cy++;
    e->cx = 0;
    e->want = 0;
    e->modified = 1;
}

static void backspace(editor_t *e)
{
    if (e->cx > 0) {
        int p = (int)utf8_prev(e->l[e->cy].s, (size_t)e->cx);
        line_erase(&e->l[e->cy], p, e->cx - p);
        e->cx = p;
    } else if (e->cy > 0) {
        line_t *prev = &e->l[e->cy - 1];
        int plen = prev->len;
        line_insert(prev, plen, e->l[e->cy].s, e->l[e->cy].len);
        delete_line(e, e->cy);
        e->cy--;
        e->cx = plen;
    } else {
        return;
    }
    e->want = col_of(&e->l[e->cy], e->cx);
    e->modified = 1;
}

static void delete_char(editor_t *e)
{
    line_t *ln = &e->l[e->cy];
    if (e->cx < ln->len) {
        int nx = (int)utf8_next(ln->s, (size_t)ln->len, (size_t)e->cx);
        line_erase(ln, e->cx, nx - e->cx);
    } else if (e->cy + 1 < e->n) {
        line_insert(ln, ln->len, e->l[e->cy + 1].s, e->l[e->cy + 1].len);
        delete_line(e, e->cy + 1);
    } else {
        return;
    }
    e->modified = 1;
}

static void clear_clip(editor_t *e)
{
    for (int i = 0; i < e->nclip; i++) free(e->clip[i]);
    free(e->clip);
    e->clip = NULL;
    e->nclip = 0;
}

static void cut_line(editor_t *e, int keep)
{
    if (!e->last_was_cut) clear_clip(e);
    if (keep) {
        e->clip = xrealloc(e->clip, (size_t)(e->nclip + 1) * sizeof *e->clip);
        e->clip[e->nclip++] = xstrndup(e->l[e->cy].s, (size_t)e->l[e->cy].len);
    }
    if (e->n == 1) {
        e->l[0].len = 0;
        e->l[0].s[0] = 0;
    } else {
        delete_line(e, e->cy);
        if (e->cy >= e->n) e->cy = e->n - 1;
    }
    e->cx = 0;
    e->want = 0;
    e->modified = 1;
}

static void paste_lines(editor_t *e)
{
    if (!e->nclip) return;
    insert_lines(e, e->cy, e->nclip);
    for (int i = 0; i < e->nclip; i++) {
        free(e->l[e->cy + i].s);
        line_set(&e->l[e->cy + i], e->clip[i], (int)strlen(e->clip[i]));
    }
    e->cy += e->nclip;
    e->cx = 0;
    e->modified = 1;
}

/* find next occurrence from the cursor; returns 1 and moves the cursor past it */
static int find_next(editor_t *e, int wrap)
{
    if (!e->search || !*e->search) return 0;
    size_t sl = strlen(e->search);
    for (int pass = 0; pass < 2; pass++) {
        int start_line = pass ? 0 : e->cy;
        int end_line = pass ? e->cy : e->n - 1;
        for (int i = start_line; i <= end_line; i++) {
            line_t *ln = &e->l[i];
            int from = (!pass && i == e->cy) ? e->cx : 0;
            if (from > ln->len) continue;
            const char *hit = mem_icase_find(ln->s + from, (size_t)(ln->len - from), e->search, sl);
            if (hit) {
                e->cy = i;
                e->cx = (int)(hit - ln->s) + (int)sl;
                e->want = col_of(ln, e->cx);
                return 1;
            }
        }
        if (!wrap) break;
    }
    return 0;
}

static void do_search(editor_t *e, int again)
{
    if (!again || !e->search) {
        char *s = dlg_input("Search", "Search for (case-insensitive):", e->search ? e->search : "");
        if (!s) return;
        if (!*s) { free(s); return; }
        free(e->search);
        e->search = s;
    }
    if (!find_next(e, 1)) snprintf(e->msg, sizeof e->msg, "Not found");
}

static void do_replace(editor_t *e)
{
    char *s = dlg_input("Replace", "Search for (case-insensitive):", e->search ? e->search : "");
    if (!s || !*s) { free(s); return; }
    char *r = dlg_input("Replace", "Replace with:", e->replace ? e->replace : "");
    if (!r) { free(s); return; }
    free(e->search);
    free(e->replace);
    e->search = s;
    e->replace = r;
    int all = 0, count = 0;
    size_t sl = strlen(s), rl = strlen(r);
    while (find_next(e, 0)) {
        int choice = 0;
        if (!all) {
            scroll_to_cursor(e);
            g_redraw_bg = editor_bg;
            choice = dlg_message("Replace", "Replace this occurrence?", "&Replace|A&ll|&Skip|&Cancel", 0);
            if (choice == 1) all = 1;
            if (choice < 0 || choice == 3) break;
            if (choice == 2) continue;
        }
        line_t *ln = &e->l[e->cy];
        int at = e->cx - (int)sl;
        line_erase(ln, at, (int)sl);
        line_insert(ln, at, r, (int)rl);
        e->cx = at + (int)rl;
        e->modified = 1;
        count++;
    }
    snprintf(e->msg, sizeof e->msg, "%d replaced", count);
}

static void do_goto_line(editor_t *e)
{
    char *s = dlg_input("Goto line", "Line number:", "");
    if (!s) return;
    long n = strtol(s, NULL, 10);
    free(s);
    if (n < 1) n = 1;
    if (n > e->n) n = e->n;
    e->cy = (int)n - 1;
    e->cx = 0;
    e->want = 0;
    e->top = MAX(0, e->cy - text_rows() / 2);
}

static int ask_save_on_exit(editor_t *e)
{
    if (!e->modified) return 1;
    int r = dlg_message("Quit", "The file has been modified. Save it?", "&Save|&Discard|&Cancel", 0);
    if (r == 0) return save(e) == 0;
    return r == 1;
}

static const char *editor_help =
    "Internal editor keys\n"
    "\n"
    "  Arrows, Home, End, PgUp, PgDn   move\n"
    "  Ctrl-Home / Ctrl-End            start / end of file\n"
    "  F2  or Ctrl-S                   save\n"
    "  F7  or Ctrl-F                   search (case-insensitive)\n"
    "  Shift-F7 or F17 or Ctrl-N       find next\n"
    "  F4  or Ctrl-R                   search and replace\n"
    "  F8  or Ctrl-Y                   delete line\n"
    "  Ctrl-K                          cut line (repeat to cut several)\n"
    "  Ctrl-U                          paste cut lines\n"
    "  Ctrl-G or Alt-L                 go to line\n"
    "  F10 or Esc                      quit (asks to save changes)\n";

int editor_run(const char *path)
{
    editor_t e;
    memset(&e, 0, sizeof e);
    e.path = path;
    if (load(&e, path) != 0) {
        for (int i = 0; i < e.n; i++) free(e.l[i].s);
        free(e.l);
        return 0;
    }
    redraw_fn saved_bg = g_redraw_bg;
    editor_t *saved_ed = cur_ed;
    cur_ed = &e;
    int saved_any = 0;
    for (;;) {
        g_redraw_bg = editor_bg;
        scroll_to_cursor(&e);
        if (!key_pending()) {
            draw(&e);
            scr_flush();
        }
        int k = key_read(-1);
        int rows = text_rows();
        if (k != KEY_RESIZE && k != KEY_NONE) e.msg[0] = 0;
        int was_cut = 0;
        switch (k) {
        case KEY_RESIZE: case KEY_NONE: break;
        case KEY_ESC: case KEY_F(10): case CTRL('q'):
            if (ask_save_on_exit(&e)) goto out;
            break;
        case KEY_F(2): case CTRL('s'):
            if (save(&e) == 0) saved_any = 1;
            break;
        case KEY_F(1):
            viewer_run_text("Help", editor_help, strlen(editor_help));
            break;
        case KEY_UP: if (e.cy > 0) { e.cy--; set_cx_from_want(&e); } break;
        case KEY_DOWN: if (e.cy < e.n - 1) { e.cy++; set_cx_from_want(&e); } break;
        case KEY_LEFT:
            if (e.cx > 0) e.cx = (int)utf8_prev(e.l[e.cy].s, (size_t)e.cx);
            else if (e.cy > 0) { e.cy--; e.cx = e.l[e.cy].len; }
            e.want = col_of(&e.l[e.cy], e.cx);
            break;
        case KEY_RIGHT:
            if (e.cx < e.l[e.cy].len) e.cx = (int)utf8_next(e.l[e.cy].s, (size_t)e.l[e.cy].len, (size_t)e.cx);
            else if (e.cy < e.n - 1) { e.cy++; e.cx = 0; }
            e.want = col_of(&e.l[e.cy], e.cx);
            break;
        case KEY_CTRL_LEFT: {
            const char *s = e.l[e.cy].s;
            int p = e.cx;
            while (p > 0 && (s[p - 1] == ' ' || s[p - 1] == '\t')) p--;
            while (p > 0 && s[p - 1] != ' ' && s[p - 1] != '\t') p--;
            e.cx = p;
            e.want = col_of(&e.l[e.cy], e.cx);
            break;
        }
        case KEY_CTRL_RIGHT: {
            const char *s = e.l[e.cy].s;
            int p = e.cx, n = e.l[e.cy].len;
            while (p < n && s[p] != ' ' && s[p] != '\t') p++;
            while (p < n && (s[p] == ' ' || s[p] == '\t')) p++;
            e.cx = p;
            e.want = col_of(&e.l[e.cy], e.cx);
            break;
        }
        case KEY_HOME: case CTRL('a'): {
            /* toggle between column 0 and the first non-blank */
            const char *s = e.l[e.cy].s;
            int fn = 0;
            while (fn < e.l[e.cy].len && (s[fn] == ' ' || s[fn] == '\t')) fn++;
            e.cx = e.cx == fn ? 0 : fn;
            e.want = col_of(&e.l[e.cy], e.cx);
            break;
        }
        case KEY_END: case CTRL('e'): e.cx = e.l[e.cy].len; e.want = col_of(&e.l[e.cy], e.cx); break;
        case KEY_PGUP:
            e.cy = MAX(0, e.cy - rows + 1);
            e.top = MAX(0, e.top - rows + 1);
            set_cx_from_want(&e);
            break;
        case KEY_PGDN:
            e.cy = MIN(e.n - 1, e.cy + rows - 1);
            e.top = MIN(MAX(0, e.n - rows), e.top + rows - 1);
            set_cx_from_want(&e);
            break;
        case KEY_CTRL_HOME: e.cy = 0; e.cx = 0; e.want = 0; break;
        case KEY_CTRL_END: e.cy = e.n - 1; e.cx = e.l[e.cy].len; e.want = col_of(&e.l[e.cy], e.cx); break;
        case KEY_ENTER: newline(&e); break;
        case KEY_BACKSPACE: backspace(&e); break;
        case KEY_DEL: case CTRL('d'): delete_char(&e); break;
        case KEY_TAB: insert_text(&e, "\t", 1); break;
        case KEY_F(7): case CTRL('f'): do_search(&e, 0); break;
        case KEY_F(17): case CTRL('n'): do_search(&e, 1); break;
        case KEY_F(4): case CTRL('r'): do_replace(&e); break;
        case KEY_F(8): case CTRL('y'): cut_line(&e, 0); break;
        case CTRL('k'): cut_line(&e, 1); was_cut = 1; break;
        case CTRL('u'): paste_lines(&e); break;
        case CTRL('g'): case KEY_ALT('l'): do_goto_line(&e); break;
        case KEY_MOUSE:
            if (g_mouse.button == 64) { e.top = MAX(0, e.top - 3); e.cy = MAX(e.top, MIN(e.cy, e.top + rows - 1)); set_cx_from_want(&e); }
            else if (g_mouse.button == 65) {
                e.top = MIN(MAX(0, e.n - rows), e.top + 3);
                e.cy = MAX(e.top, MIN(e.cy, e.top + rows - 1));
                set_cx_from_want(&e);
            } else if (g_mouse.press && g_mouse.button == 0) {
                if (g_mouse.y == ROWS - 1) {
                    int f = keybar_hit(g_mouse.x);
                    if (f == 2 && save(&e) == 0) saved_any = 1;
                    if (f == 7) do_search(&e, 0);
                    if (f == 4) do_replace(&e);
                    if (f == 10 && ask_save_on_exit(&e)) goto out;
                } else if (g_mouse.y >= 1 && g_mouse.y < ROWS - 1) {
                    int ln = e.top + g_mouse.y - 1;
                    if (ln < e.n) {
                        e.cy = ln;
                        e.want = g_mouse.x + e.left;
                        set_cx_from_want(&e);
                    }
                }
            }
            break;
        default:
            if (k >= 32 && k < KEY_SPECIAL && k != 127) {
                char u[4];
                insert_text(&e, u, utf8_encode((uint32_t)k, u));
            }
            break;
        }
        e.last_was_cut = was_cut;
        if (e.cy >= e.n) e.cy = e.n - 1;
        if (e.cx > e.l[e.cy].len) e.cx = e.l[e.cy].len;
    }
out:
    for (int i = 0; i < e.n; i++) free(e.l[i].s);
    free(e.l);
    free(e.search);
    free(e.replace);
    clear_clip(&e);
    g_redraw_bg = saved_bg;
    cur_ed = saved_ed;
    scr_cursor(-1, -1);
    return saved_any;
}
