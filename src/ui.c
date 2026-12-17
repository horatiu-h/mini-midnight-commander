/* ui.c - dialogs: message boxes, input boxes, list pickers, line editor, progress window */
#include "mmc.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

redraw_fn g_redraw_bg;

void ui_redraw_bg(void)
{
    if (g_redraw_bg) g_redraw_bg();
    else scr_clear(C_DEFAULT);
}

void dlg_draw_frame(int y, int x, int h, int w, const char *title, int color)
{
    for (int i = 0; i < h; i++) scr_fill(y + i, x, w, ' ', color);
    scr_box(y, x + 1, h, w - 2, color, 1);
    if (title && *title) {
        int tw = MIN(str_width(title) + 2, w - 6);
        int tx = x + (w - tw) / 2;
        scr_putc(y, tx, color == C_ERROR ? C_ERROR : C_DIALOG_TITLE, ' ');
        scr_put(y, tx + 1, tw - 2, color == C_ERROR ? C_ERROR : C_DIALOG_TITLE, title);
        scr_putc(y, tx + tw - 1, color == C_ERROR ? C_ERROR : C_DIALOG_TITLE, ' ');
    }
    scr_shadow(y, x, h, w);
}

/* ---------------------------------------------------------------- text wrapping */

/* split msg into lines no wider than maxw; returns count, lines are malloc'd */
static int wrap_text(const char *msg, int maxw, char ***out)
{
    char **v = NULL;
    int n = 0, cap = 0;
    const char *p = msg;
    while (*p || n == 0) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        /* break the paragraph by width */
        size_t start = 0;
        do {
            size_t pos = start, last_space = 0;
            int w = 0;
            while (pos < len) {
                uint32_t cp;
                int k = utf8_decode(p + pos, len - pos, &cp);
                int cw = cp < 32 ? 1 : cp_width(cp);
                if (w + cw > maxw) break;
                if (cp == ' ') last_space = pos;
                w += cw;
                pos += (size_t)k;
            }
            size_t end = pos;
            if (pos < len && last_space > start) end = last_space;
            if (n == cap) {
                cap = cap ? cap * 2 : 8;
                v = xrealloc(v, (size_t)cap * sizeof *v);
            }
            v[n++] = xstrndup(p + start, end - start);
            start = end;
            while (start < len && p[start] == ' ') start++;
        } while (start < len);
        if (!eol) break;
        p = eol + 1;
    }
    *out = v;
    return n;
}

static void free_lines(char **v, int n)
{
    for (int i = 0; i < n; i++) free(v[i]);
    free(v);
}

/* ---------------------------------------------------------------- buttons */

typedef struct {
    char label[32];
    int hot; /* lowercase hotkey */
    int w;
} button_t;

static int parse_buttons(const char *spec, button_t *b, int max)
{
    int n = 0;
    const char *p = spec;
    while (*p && n < max) {
        const char *e = strchr(p, '|');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        size_t j = 0;
        b[n].hot = 0;
        for (size_t i = 0; i < len && j < sizeof b[n].label - 1; i++) {
            if (p[i] == '&' && i + 1 < len) {
                b[n].hot = tolower((unsigned char)p[i + 1]);
                continue;
            }
            b[n].label[j++] = p[i];
        }
        b[n].label[j] = 0;
        if (!b[n].hot) b[n].hot = tolower((unsigned char)b[n].label[0]);
        b[n].w = (int)strlen(b[n].label) + 4;
        n++;
        if (!e) break;
        p = e + 1;
    }
    return n;
}

static int buttons_width(button_t *b, int n)
{
    int w = 0;
    for (int i = 0; i < n; i++) w += b[i].w + (i ? 1 : 0);
    return w;
}

static void draw_buttons(int y, int x, int w, button_t *b, int n, int focus, int base, int focus_color)
{
    int bx = x + (w - buttons_width(b, n)) / 2;
    for (int i = 0; i < n; i++) {
        int c = i == focus ? focus_color : base;
        char buf[48];
        snprintf(buf, sizeof buf, "[ %s ]", b[i].label);
        scr_put(y, bx, b[i].w, c, buf);
        /* hotkey highlight */
        const char *l = b[i].label;
        for (int k = 0; l[k]; k++)
            if (tolower((unsigned char)l[k]) == b[i].hot) {
                if (i != focus && base != C_ERROR) scr_set_color(y, bx + 2 + k, 1, C_DIALOG_HOT);
                break;
            }
        bx += b[i].w + 1;
    }
}

static int button_hit(int y, int x, int w, button_t *b, int n, int my, int mx)
{
    if (my != y) return -1;
    int bx = x + (w - buttons_width(b, n)) / 2;
    for (int i = 0; i < n; i++) {
        if (mx >= bx && mx < bx + b[i].w) return i;
        bx += b[i].w + 1;
    }
    return -1;
}

int dlg_message(const char *title, const char *msg, const char *buttons, int error)
{
    button_t b[8];
    int nb = parse_buttons(buttons ? buttons : "&OK", b, 8);
    int focus = 0;
    int base = error ? C_ERROR : C_DIALOG, fc = error ? C_ERROR_FOCUS : C_DIALOG_FOCUS;
    for (;;) {
        int maxw = MAX(20, COLS - 10);
        char **lines;
        int nl = wrap_text(msg, maxw - 4, &lines);
        int w = MAX(buttons_width(b, nb), title ? str_width(title) + 4 : 0);
        for (int i = 0; i < nl; i++) w = MAX(w, str_width(lines[i]));
        w = MIN(w + 6, COLS - 2);
        int h = MIN(nl, ROWS - 6) + 4;
        int y = (ROWS - h) / 2, x = (COLS - w) / 2;

        ui_redraw_bg();
        dlg_draw_frame(y, x, h, w, title, base);
        for (int i = 0; i < nl && i < h - 4; i++) {
            int lw = str_width(lines[i]);
            scr_put(y + 1 + i, x + MAX(3, (w - lw) / 2), w - 6, base, lines[i]);
        }
        draw_buttons(y + h - 2, x, w, b, nb, focus, base, fc);
        free_lines(lines, nl);
        scr_cursor(-1, -1);
        scr_flush();

        int k = key_read(-1);
        switch (k) {
        case KEY_RESIZE: break;
        case KEY_ESC: case KEY_F(10): case CTRL('c'): case CTRL('g'): return -1;
        case KEY_ENTER: return focus;
        case KEY_LEFT: case KEY_SHIFT_TAB: case KEY_UP: focus = (focus + nb - 1) % nb; break;
        case KEY_RIGHT: case KEY_TAB: case KEY_DOWN: focus = (focus + 1) % nb; break;
        case KEY_MOUSE:
            if (g_mouse.press && g_mouse.button == 0) {
                int i = button_hit(y + h - 2, x, w, b, nb, g_mouse.y, g_mouse.x);
                if (i >= 0) return i;
            }
            break;
        default:
            if (k > 0 && k < 128 && k != ' ') {
                for (int i = 0; i < nb; i++)
                    if (b[i].hot == tolower(k)) return i;
            } else if (k == ' ') {
                return focus;
            }
            break;
        }
    }
}

int dlg_confirm(const char *title, const char *msg)
{
    return dlg_message(title, msg, "&Yes|&No", 0) == 0;
}

void dlg_error(const char *fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    dlg_message("Error", buf, "&OK", 1);
}

void dlg_info(const char *title, const char *fmt, ...)
{
    char buf[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    dlg_message(title, buf, "&OK", 0);
}

/* ---------------------------------------------------------------- line editor */

void le_init(lineedit_t *le, const char *s)
{
    memset(le, 0, sizeof *le);
    le_set(le, s ? s : "");
}

void le_free(lineedit_t *le)
{
    free(le->buf);
    memset(le, 0, sizeof *le);
}

void le_set(lineedit_t *le, const char *s)
{
    size_t n = strlen(s);
    if (n + 1 > le->cap) {
        le->cap = n + 64;
        le->buf = xrealloc(le->buf, le->cap);
    }
    memcpy(le->buf, s, n + 1);
    le->len = n;
    le->pos = n;
    le->scroll = 0;
}

void le_insert(lineedit_t *le, const char *s)
{
    size_t n = strlen(s);
    if (le->len + n + 1 > le->cap) {
        le->cap = (le->len + n + 1) * 2;
        le->buf = xrealloc(le->buf, le->cap);
    }
    memmove(le->buf + le->pos + n, le->buf + le->pos, le->len - le->pos + 1);
    memcpy(le->buf + le->pos, s, n);
    le->len += n;
    le->pos += n;
}

static void le_delete_range(lineedit_t *le, size_t a, size_t b)
{
    if (b <= a) return;
    memmove(le->buf + a, le->buf + b, le->len - b + 1);
    le->len -= b - a;
    if (le->pos > b) le->pos -= b - a;
    else if (le->pos > a) le->pos = a;
}

int le_key(lineedit_t *le, int k)
{
    switch (k) {
    case KEY_LEFT: case CTRL('b'): le->pos = utf8_prev(le->buf, le->pos); return 1;
    case KEY_RIGHT: case CTRL('f'): le->pos = utf8_next(le->buf, le->len, le->pos); return 1;
    case KEY_HOME: case CTRL('a'): le->pos = 0; return 1;
    case KEY_END: case CTRL('e'): le->pos = le->len; return 1;
    case KEY_BACKSPACE:
        if (le->pos) le_delete_range(le, utf8_prev(le->buf, le->pos), le->pos);
        return 1;
    case KEY_DEL: case CTRL('d'):
        if (le->pos < le->len) le_delete_range(le, le->pos, utf8_next(le->buf, le->len, le->pos));
        return 1;
    case CTRL('k'): le_delete_range(le, le->pos, le->len); return 1;
    case CTRL('u'): le_delete_range(le, 0, le->pos); return 1;
    case CTRL('w'): case KEY_ALT(KEY_BACKSPACE): {
        size_t p = le->pos;
        while (p > 0 && le->buf[p - 1] == ' ') p--;
        while (p > 0 && le->buf[p - 1] != ' ' && le->buf[p - 1] != '/') p--;
        if (p == le->pos && p > 0) p--;
        le_delete_range(le, p, le->pos);
        return 1;
    }
    case KEY_CTRL_LEFT: case KEY_ALT('b'): {
        size_t p = le->pos;
        while (p > 0 && !isalnum((unsigned char)le->buf[p - 1])) p--;
        while (p > 0 && isalnum((unsigned char)le->buf[p - 1])) p--;
        le->pos = p;
        return 1;
    }
    case KEY_CTRL_RIGHT: case KEY_ALT('f'): {
        size_t p = le->pos;
        while (p < le->len && !isalnum((unsigned char)le->buf[p])) p++;
        while (p < le->len && isalnum((unsigned char)le->buf[p])) p++;
        le->pos = p;
        return 1;
    }
    default:
        if (k >= 32 && k < KEY_SPECIAL && k != 127) {
            char u[5];
            u[utf8_encode((uint32_t)k, u)] = 0;
            le_insert(le, u);
            return 1;
        }
        return 0;
    }
}

void le_draw(lineedit_t *le, int y, int x, int w, int color, int show_cursor)
{
    if (w < 2) return;
    /* column of the cursor */
    char save = le->buf[le->pos];
    le->buf[le->pos] = 0;
    int ccol = str_width(le->buf);
    le->buf[le->pos] = save;
    if (ccol < le->scroll) le->scroll = ccol;
    if (ccol >= le->scroll + w) le->scroll = ccol - w + 1;
    /* find the byte where column `scroll` starts */
    size_t p = 0;
    int col = 0;
    while (p < le->len && col < le->scroll) {
        uint32_t cp;
        int k = utf8_decode(le->buf + p, le->len - p, &cp);
        col += cp < 32 ? 1 : cp_width(cp);
        p += (size_t)k;
    }
    scr_fill(y, x, w, ' ', color);
    scr_putn(y, x, w, color, le->buf + p, le->len - p);
    if (show_cursor) scr_cursor(y, x + ccol - le->scroll);
}

char *dlg_input(const char *title, const char *prompt, const char *initial)
{
    lineedit_t le;
    le_init(&le, initial);
    button_t b[2];
    int nb = parse_buttons("&OK|&Cancel", b, 2);
    char *result = NULL;
    for (;;) {
        int w = MIN(MAX(56, str_width(prompt) + 8), COLS - 4);
        char **lines;
        int nl = wrap_text(prompt, w - 6, &lines);
        int h = nl + 5;
        int y = (ROWS - h) / 2, x = (COLS - w) / 2;
        ui_redraw_bg();
        dlg_draw_frame(y, x, h, w, title, C_DIALOG);
        for (int i = 0; i < nl; i++) scr_put(y + 1 + i, x + 3, w - 6, C_DIALOG, lines[i]);
        free_lines(lines, nl);
        le_draw(&le, y + 1 + nl, x + 3, w - 6, C_INPUT, 1);
        draw_buttons(y + h - 2, x, w, b, nb, -1, C_DIALOG, C_DIALOG_FOCUS);
        scr_flush();
        int k = key_read(-1);
        if (k == KEY_RESIZE) continue;
        if (k == KEY_ENTER) { result = xstrdup(le.buf); break; }
        if (k == KEY_ESC || k == KEY_F(10) || k == CTRL('c') || k == CTRL('g')) break;
        if (k == KEY_MOUSE) {
            if (g_mouse.press && g_mouse.button == 0) {
                int i = button_hit(y + h - 2, x, w, b, nb, g_mouse.y, g_mouse.x);
                if (i == 0) { result = xstrdup(le.buf); break; }
                if (i == 1) break;
            }
            continue;
        }
        le_key(&le, k);
    }
    le_free(&le);
    scr_cursor(-1, -1);
    return result;
}

/* ---------------------------------------------------------------- list picker */

int dlg_list(const char *title, const char **items, int n, int initial)
{
    int cur = initial < 0 ? 0 : MIN(initial, n - 1), top = 0;
    if (n <= 0) return -1;
    char search[64] = "";
    size_t slen = 0;
    for (;;) {
        int w = title ? str_width(title) + 6 : 20;
        for (int i = 0; i < n; i++) w = MAX(w, str_width(items[i]) + 6);
        w = MIN(w, COLS - 4);
        int h = MIN(n + 2, ROWS - 4);
        int y = (ROWS - h) / 2, x = (COLS - w) / 2;
        int vis = h - 2;
        if (cur < top) top = cur;
        if (cur >= top + vis) top = cur - vis + 1;

        ui_redraw_bg();
        dlg_draw_frame(y, x, h, w, title, C_MENU);
        for (int i = 0; i < vis && top + i < n; i++) {
            int c = top + i == cur ? C_MENU_SEL : C_MENU;
            scr_fill(y + 1 + i, x + 2, w - 4, ' ', c);
            scr_put(y + 1 + i, x + 3, w - 6, c, items[top + i]);
        }
        if (top > 0) scr_putc(y, x + w - 4, C_MENU, box_ch(BX_ARROW_UP));
        if (top + vis < n) scr_putc(y + h - 1, x + w - 4, C_MENU, box_ch(BX_ARROW_DN));
        if (slen) scr_printf(y + h - 1, x + 3, w - 8, C_MENU_HOT, " %s ", search);
        scr_cursor(-1, -1);
        scr_flush();

        int k = key_read(-1);
        switch (k) {
        case KEY_RESIZE: break;
        case KEY_ESC: case KEY_F(10): case CTRL('c'): case CTRL('g'): return -1;
        case KEY_ENTER: return cur;
        case KEY_UP: case CTRL('p'): cur = cur > 0 ? cur - 1 : n - 1; slen = 0; break;
        case KEY_DOWN: case CTRL('n'): cur = cur < n - 1 ? cur + 1 : 0; slen = 0; break;
        case KEY_PGUP: cur = MAX(0, cur - vis); break;
        case KEY_PGDN: cur = MIN(n - 1, cur + vis); break;
        case KEY_HOME: cur = 0; break;
        case KEY_END: cur = n - 1; break;
        case KEY_BACKSPACE: if (slen) search[--slen] = 0; break;
        case KEY_MOUSE:
            if (g_mouse.button == 64) cur = MAX(0, cur - 3);
            else if (g_mouse.button == 65) cur = MIN(n - 1, cur + 3);
            else if (g_mouse.press && g_mouse.button == 0) {
                int i = g_mouse.y - y - 1 + top;
                if (g_mouse.x > x && g_mouse.x < x + w - 1 && g_mouse.y > y && g_mouse.y < y + h - 1 && i < n) {
                    if (i == cur || g_mouse.dbl) return i;
                    cur = i;
                } else if (g_mouse.y < y || g_mouse.y >= y + h || g_mouse.x < x || g_mouse.x >= x + w) {
                    return -1;
                }
            }
            break;
        default:
            /* type-ahead: jump to the first item containing the typed text */
            if (k >= 32 && k < 127 && slen < sizeof search - 1) {
                search[slen++] = (char)k;
                search[slen] = 0;
                for (int i = 0; i < n; i++) {
                    int j = (cur + i) % n;
                    if (mem_icase_find(items[j], strlen(items[j]), search, slen)) { cur = j; break; }
                }
            }
            break;
        }
    }
}

/* ---------------------------------------------------------------- progress */

void progress_begin(progress_t *p, const char *title)
{
    p->title = title;
    p->last_draw = 0;
    p->aborted = 0;
}

static void draw_bar(int y, int x, int w, unsigned long long done, unsigned long long total)
{
    int fillw = total ? (int)((double)done / (double)total * (w - 7)) : 0;
    if (fillw > w - 7) fillw = w - 7;
    scr_fill(y, x, w - 7, ' ', C_INPUT);
    scr_fill(y, x, fillw, g_utf8 ? 0x2588 : '#', C_DIALOG_TITLE);
    scr_set_color(y, x, fillw, C_DIALOG);
    scr_printf(y, x + w - 6, 6, C_DIALOG, "%3d%%", total ? (int)(done * 100 / total) : 0);
}

int progress_update(progress_t *p, const char *line1, const char *line2,
                    unsigned long long done, unsigned long long total,
                    unsigned long long file_done, unsigned long long file_total)
{
    long long t = now_ms();
    /* poll the keyboard for Esc, without blocking */
    while (key_pending()) {
        int k = key_read(0);
        if (k == KEY_ESC || k == CTRL('c') || k == KEY_F(10)) {
            if (dlg_confirm(p->title, "Abort the operation?")) {
                p->aborted = 1;
                return 1;
            }
            p->last_draw = 0;
        }
        if (k == KEY_NONE) break;
    }
    if (t - p->last_draw < 80) return 0;
    p->last_draw = t;
    int w = MIN(64, COLS - 4), h = 9;
    int y = (ROWS - h) / 2, x = (COLS - w) / 2;
    ui_redraw_bg();
    dlg_draw_frame(y, x, h, w, p->title, C_DIALOG);
    scr_put(y + 1, x + 3, w - 6, C_DIALOG, line1 ? line1 : "");
    scr_put(y + 2, x + 3, w - 6, C_DIALOG, line2 ? line2 : "");
    draw_bar(y + 3, x + 3, w - 6, file_done, file_total);
    char a[32], b[32];
    fmt_size_human(a, sizeof a, done);
    fmt_size_human(b, sizeof b, total);
    scr_printf(y + 5, x + 3, w - 6, C_DIALOG, "Total: %s / %s", a, b);
    draw_bar(y + 6, x + 3, w - 6, done, total);
    scr_put(y + 7, x + (w - 16) / 2, 16, C_DIALOG_HOT, "Esc to abort");
    scr_cursor(-1, -1);
    scr_flush();
    return 0;
}

void progress_end(progress_t *p)
{
    (void)p;
}

/* ---------------------------------------------------------------- function key bar */

static int keybar_slot(int i)
{
    return i * COLS / 10;
}

void draw_keybar(const char *const labels[10])
{
    int y = ROWS - 1;
    scr_fill(y, 0, COLS, ' ', C_KEYLABEL);
    for (int i = 0; i < 10; i++) {
        int x = keybar_slot(i), w = keybar_slot(i + 1) - x;
        char num[12];
        snprintf(num, sizeof num, "%d", i + 1);
        int nw = (int)strlen(num);
        scr_put(y, x, nw, C_KEYNUM, num);
        scr_fill(y, x + nw, w - nw, ' ', C_KEYLABEL);
        scr_put(y, x + nw, w - nw, C_KEYLABEL, labels[i] ? labels[i] : "");
    }
}

int keybar_hit(int x)
{
    for (int i = 0; i < 10; i++)
        if (x >= keybar_slot(i) && x < keybar_slot(i + 1)) return i + 1;
    return 0;
}
