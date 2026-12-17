/* viewer.c - internal file viewer (F3): text with/without wrapping, hex mode, search, goto */
#include "mmc.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define READ_CAP (256u << 20) /* files without a usable size (/proc, ...) are read up to this */

typedef struct {
    const char *title;
    const unsigned char *d;
    size_t n;
    int hex, wrap;
    size_t top;  /* byte offset of the first visible row */
    int left;    /* horizontal scroll (nowrap) */
    char *search;
    size_t found, found_len;
    int has_found;
} viewer_t;

static int text_rows(void) { return ROWS - 2; }

static int hex_bpr(void) { return COLS >= 16 * 4 + 12 ? 16 : 8; }

/* walk (and optionally draw) one text row starting at off; returns the next row's offset */
static size_t text_row(viewer_t *v, size_t off, int y, int draw)
{
    int col = 0, maxc = COLS;
    size_t p = off;
    if (draw) scr_fill(y, 0, COLS, ' ', C_VIEW);
    while (p < v->n) {
        unsigned char c = v->d[p];
        if (c == '\n') return p + 1;
        uint32_t cp;
        int k, w;
        if (c == '\t') {
            cp = ' ';
            k = 1;
            w = 8 - (col % 8);
        } else if (c == '\r' && p + 1 < v->n && v->d[p + 1] == '\n') {
            p++;
            continue;
        } else {
            k = utf8_decode((const char *)v->d + p, v->n - p, &cp);
            if (cp == 0xFFFD && k == 1) cp = '.';
            if (!g_utf8 && cp >= 0x80) { cp = '.'; k = 1; }
            if (cp < 32 || cp == 127 || (cp >= 0x80 && cp < 0xA0)) cp = '.';
            w = cp_width(cp);
            if (w == 0) { p += (size_t)k; continue; }
        }
        if (v->wrap && col + w > maxc) return p;
        if (draw) {
            int sx = v->wrap ? col : col - v->left;
            int color = (v->has_found && p >= v->found && p < v->found + v->found_len) ? C_VIEW_FOUND : C_VIEW;
            if (c == '\t') {
                for (int i = 0; i < w; i++)
                    if (sx + i >= 0 && sx + i < COLS) scr_putc(y, sx + i, color, ' ');
            } else if (sx >= 0 && sx + w <= COLS) {
                char u[4];
                int ul = utf8_encode(cp, u);
                scr_putn(y, sx, w, color, u, (size_t)ul);
            }
        }
        col += w;
        p += (size_t)k;
    }
    return v->n;
}

/* start of the row before off */
static size_t text_prev(viewer_t *v, size_t off)
{
    if (off == 0) return 0;
    size_t ls = off - 1, limit = off > (1u << 16) ? off - (1u << 16) : 0;
    while (ls > limit && v->d[ls - 1] != '\n') ls--;
    if (!v->wrap) return ls;
    size_t r = ls;
    for (;;) {
        size_t nx = text_row(v, r, 0, 0);
        if (nx >= off || nx == r) return r;
        r = nx;
    }
}

static size_t row_start_of(viewer_t *v, size_t off)
{
    if (v->hex) return off - off % (size_t)hex_bpr();
    size_t ls = off;
    while (ls > 0 && v->d[ls - 1] != '\n') ls--;
    if (!v->wrap) return ls;
    size_t r = ls;
    for (;;) {
        size_t nx = text_row(v, r, 0, 0);
        if (nx > off || nx == r || nx >= v->n) return r;
        r = nx;
    }
}

static void move_rows(viewer_t *v, int delta)
{
    if (v->hex) {
        long long bpr = hex_bpr();
        long long t = (long long)v->top + delta * bpr;
        long long maxtop = v->n ? (long long)((v->n - 1) / (size_t)bpr) * bpr : 0;
        if (t > maxtop) t = maxtop;
        if (t < 0) t = 0;
        v->top = (size_t)t;
        return;
    }
    for (; delta > 0; delta--) {
        size_t nx = text_row(v, v->top, 0, 0);
        if (nx >= v->n) break;
        v->top = nx;
    }
    for (; delta < 0; delta++) {
        if (v->top == 0) break;
        v->top = text_prev(v, v->top);
    }
}

static void go_end(viewer_t *v)
{
    if (v->hex) {
        move_rows(v, INT32_MAX / 32);
        move_rows(v, -(text_rows() - 1));
        return;
    }
    /* start of the last row (a trailing newline does not open a new row), then up a page */
    v->top = row_start_of(v, v->n ? v->n - (v->d[v->n - 1] == '\n') : 0);
    move_rows(v, -(text_rows() - 1));
}

static void draw(viewer_t *v)
{
    int rows = text_rows();
    scr_fill(0, 0, COLS, ' ', C_VIEW_STATUS);
    char st[128];
    size_t pct = v->n ? (v->top * 100 / v->n) : 100;
    snprintf(st, sizeof st, "  %zu/%zu  %3zu%%  %s%s", v->top, v->n, pct, v->hex ? "[hex]" : "",
             (!v->hex && v->wrap) ? "[wrap]" : "");
    int sw = (int)strlen(st);
    scr_put(0, 0, COLS - sw - 1, C_VIEW_STATUS, v->title);
    scr_put(0, COLS - sw - 1, sw, C_VIEW_STATUS, st);
    if (v->hex) {
        int bpr = hex_bpr();
        size_t off = v->top;
        for (int r = 0; r < rows; r++, off += (size_t)bpr) {
            int y = 1 + r;
            scr_fill(y, 0, COLS, ' ', C_VIEW);
            if (off >= v->n) continue;
            scr_printf(y, 0, 10, C_VIEW_BOLD, "%08zx", off);
            for (int i = 0; i < bpr && off + (size_t)i < v->n; i++) {
                size_t o = off + (size_t)i;
                unsigned char c = v->d[o];
                int hl = v->has_found && o >= v->found && o < v->found + v->found_len;
                int color = hl ? C_VIEW_FOUND : C_VIEW;
                scr_printf(y, 10 + i * 3 + (i >= bpr / 2 ? 1 : 0), 2, color, "%02x", c);
                char a = (c >= 32 && c < 127) ? (char)c : '.';
                scr_putc(y, 10 + bpr * 3 + 2 + i, color, (uint32_t)a);
            }
        }
    } else {
        size_t off = v->top;
        for (int r = 0; r < rows; r++) {
            if (off >= v->n) {
                scr_fill(1 + r, 0, COLS, ' ', C_VIEW);
                continue;
            }
            off = text_row(v, off, 1 + r, 1);
        }
    }
    const char *const keys[10] = {"Help", v->wrap ? "UnWrap" : "Wrap", "Quit", v->hex ? "Ascii" : "Hex",
                                  "Goto", "", "Search", "", "", "Quit"};
    draw_keybar(keys);
    scr_cursor(-1, -1);
}

static void do_search(viewer_t *v, int again)
{
    if (!again || !v->search) {
        char *s = dlg_input("Search", "Search for (case-insensitive):", v->search ? v->search : "");
        if (!s) return;
        if (!*s) { free(s); return; }
        free(v->search);
        v->search = s;
        again = 0;
    }
    size_t nl = strlen(v->search);
    size_t from = v->has_found ? v->found + 1 : v->top;
    if (!again && !v->has_found) from = v->top;
    const char *hit = from < v->n ? mem_icase_find((const char *)v->d + from, v->n - from, v->search, nl) : NULL;
    if (!hit && from > 0) {
        hit = mem_icase_find((const char *)v->d, v->n, v->search, nl);
        if (hit && (size_t)(hit - (const char *)v->d) >= from) hit = NULL;
    }
    if (!hit) {
        dlg_info("Search", "\"%s\" not found", v->search);
        v->has_found = 0;
        return;
    }
    v->found = (size_t)(hit - (const char *)v->d);
    v->found_len = nl;
    v->has_found = 1;
    /* scroll so the match is visible, leaving a few rows of context above */
    size_t rs = row_start_of(v, v->found);
    size_t probe = v->top;
    int visible = 0;
    if (rs >= v->top) {
        for (int r = 0; r < text_rows() - 1 && probe < v->n; r++) {
            if (probe == rs) { visible = 1; break; }
            probe = v->hex ? probe + (size_t)hex_bpr() : text_row(v, probe, 0, 0);
        }
    }
    if (!visible) {
        v->top = rs;
        move_rows(v, -3);
    }
    if (!v->hex && !v->wrap) {
        /* horizontal: make the match column visible */
        size_t ls = v->found;
        while (ls > 0 && v->d[ls - 1] != '\n') ls--;
        int col = (int)(v->found - ls);
        if (col < v->left || col >= v->left + COLS - 8) v->left = MAX(0, col - COLS / 3);
    }
}

static void do_goto(viewer_t *v)
{
    char *s = dlg_input("Goto", "Line number, or byte offset as 0x<hex> or <n>%:", "");
    if (!s) return;
    char *end;
    errno = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        unsigned long long off = strtoull(s + 2, &end, 16);
        if (!errno && end != s + 2) {
            if (off > v->n) off = v->n;
            v->top = row_start_of(v, (size_t)off);
        }
    } else {
        unsigned long long n = strtoull(s, &end, 10);
        if (!errno && end != s && *end == '%') {
            if (n > 100) n = 100;
            size_t off = (size_t)((double)v->n * (double)n / 100.0);
            v->top = row_start_of(v, off >= v->n && v->n ? v->n - 1 : off);
        } else if (!errno && end != s && !*end) {
            if (v->hex) {
                v->top = row_start_of(v, (size_t)MIN((unsigned long long)v->n, n));
            } else {
                size_t off = 0;
                for (unsigned long long line = 1; line < n && off < v->n; off++)
                    if (v->d[off] == '\n') line++;
                v->top = row_start_of(v, off);
            }
        }
    }
    free(s);
}

static viewer_t *cur_viewer;

static void viewer_bg(void)
{
    if (cur_viewer) draw(cur_viewer);
}

static void view_loop(viewer_t *v)
{
    redraw_fn saved = g_redraw_bg;
    viewer_t *saved_v = cur_viewer;
    g_redraw_bg = viewer_bg;
    for (;;) {
        cur_viewer = v;
        draw(v);
        scr_flush();
        int k = key_read(-1);
        int page = text_rows() - 1;
        switch (k) {
        case KEY_RESIZE: break;
        case 'q': case 'Q': case KEY_ESC: case KEY_F(3): case KEY_F(10): case CTRL('c'):
            g_redraw_bg = saved;
            cur_viewer = saved_v;
            return;
        case KEY_UP: case 'k': case CTRL('p'): move_rows(v, -1); break;
        case KEY_DOWN: case 'j': case CTRL('n'): case KEY_ENTER: move_rows(v, 1); break;
        case KEY_PGUP: case 'b': case KEY_ALT('v'): move_rows(v, -page); break;
        case KEY_PGDN: case ' ': case CTRL('v'): move_rows(v, page); break;
        case KEY_HOME: case 'g': case KEY_CTRL_HOME: v->top = 0; v->left = 0; break;
        case KEY_END: case 'G': case KEY_CTRL_END: go_end(v); break;
        case KEY_LEFT: case 'h': if (!v->wrap && !v->hex) v->left = MAX(0, v->left - 8); break;
        case KEY_RIGHT: case 'l': if (!v->wrap && !v->hex) v->left += 8; break;
        case KEY_F(2): case 'w':
            v->wrap = !v->wrap;
            v->left = 0;
            if (!v->hex) v->top = row_start_of(v, v->top);
            break;
        case KEY_F(4):
            v->hex = !v->hex;
            v->top = row_start_of(v, v->top);
            break;
        case KEY_F(5): do_goto(v); break;
        case KEY_F(7): case '/': do_search(v, 0); break;
        case 'n': case KEY_F(17): do_search(v, 1); break;
        case KEY_F(1):
            if (v->title && strcmp(v->title, "Help")) {
                viewer_run_text("Help", g_help_text, strlen(g_help_text));
            }
            break;
        case KEY_MOUSE:
            if (g_mouse.button == 64) move_rows(v, -3);
            else if (g_mouse.button == 65) move_rows(v, 3);
            else if (g_mouse.press && g_mouse.button == 0 && g_mouse.y == ROWS - 1) {
                int f = keybar_hit(g_mouse.x);
                if (f == 3 || f == 10) { g_redraw_bg = saved; cur_viewer = saved_v; return; }
                if (f == 2) { v->wrap = !v->wrap; v->left = 0; }
                if (f == 4) { v->hex = !v->hex; v->top = row_start_of(v, v->top); }
                if (f == 7) do_search(v, 0);
                if (f == 5) do_goto(v);
            }
            break;
        default: break;
        }
    }
}

void viewer_run_text(const char *title, const char *text, size_t len)
{
    viewer_t v;
    memset(&v, 0, sizeof v);
    v.title = title;
    v.d = (const unsigned char *)text;
    v.n = len;
    v.wrap = 1;
    view_loop(&v);
    free(v.search);
}

void viewer_run(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        dlg_error("Cannot open\n%s\n%s", path, strerror(errno));
        return;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || S_ISDIR(st.st_mode)) {
        close(fd);
        return;
    }
    if (!S_ISREG(st.st_mode)) {
        close(fd);
        dlg_error("Not a regular file:\n%s", path);
        return;
    }
    viewer_t v;
    memset(&v, 0, sizeof v);
    v.title = path;
    v.wrap = 0;
    void *map = NULL;
    unsigned char *heap = NULL;
    if (st.st_size > 0) {
        map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map == MAP_FAILED) map = NULL;
    }
    if (map) {
        v.d = map;
        v.n = (size_t)st.st_size;
    } else {
        /* size unknown (procfs, sysfs) or mmap refused: read it */
        size_t cap = 65536, n = 0;
        heap = xmalloc(cap);
        for (;;) {
            if (n == cap) {
                if (cap >= READ_CAP) break;
                cap *= 2;
                heap = xrealloc(heap, cap);
            }
            ssize_t r = read(fd, heap + n, cap - n);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            n += (size_t)r;
        }
        v.d = heap;
        v.n = n;
    }
    close(fd);
    /* binary content opens in hex mode */
    size_t probe = MIN(v.n, (size_t)8192), zeros = 0;
    for (size_t i = 0; i < probe; i++) zeros += v.d[i] == 0;
    if (zeros > 0) v.hex = 1;
    view_loop(&v);
    if (map) munmap(map, (size_t)st.st_size);
    free(heap);
    free(v.search);
}
