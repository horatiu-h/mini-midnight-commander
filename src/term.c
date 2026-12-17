/* term.c - terminal layer: raw mode, double-buffered screen, key and mouse decoding.
 * Speaks plain ANSI/xterm escape sequences; needs no terminfo database or curses. */
#include "mmc.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

int ROWS = 24, COLS = 80;
int g_utf8 = 1;
int g_mouse_on = 1;
int g_mono = 0;
mouse_ev_t g_mouse;

typedef struct {
    uint32_t ch;
    uint8_t color;
    uint8_t width; /* 0 = right half of a wide char */
} cell_t;

static cell_t *front, *back;
static int buf_rows, buf_cols;
static int cur_y = -1, cur_x = -1; /* requested visible cursor */
static struct termios orig_tio;
static int raw_on;
static volatile sig_atomic_t winch_flag;
static strbuf_t out;

struct pair { signed char fg, bg; unsigned char bold, rev; };

/* mc-like default colours: 0 black 1 red 2 green 3 brown 4 blue 5 magenta 6 cyan 7 grey,
 * +8 bright. -1 = terminal default */
static const struct pair pairs_color[C_COUNT] = {
    [C_DEFAULT] = {-1, -1, 0, 0},
    [C_PANEL] = {7, 4, 0, 0},
    [C_PANEL_DIR] = {15, 4, 1, 0},
    [C_PANEL_EXE] = {10, 4, 1, 0},
    [C_PANEL_LINK] = {7, 4, 0, 0},
    [C_PANEL_SPECIAL] = {13, 4, 1, 0},
    [C_PANEL_STALE] = {9, 4, 1, 0},
    [C_PANEL_HEADER] = {11, 4, 1, 0},
    [C_PANEL_MARKED] = {11, 4, 1, 0},
    [C_CURSOR] = {0, 6, 0, 0},
    [C_CURSOR_MARKED] = {11, 6, 1, 0},
    [C_PANEL_TITLE_ACTIVE] = {0, 7, 0, 0},
    [C_MENUBAR] = {0, 6, 0, 0},
    [C_MENU] = {15, 6, 1, 0},
    [C_MENU_SEL] = {15, 0, 1, 0},
    [C_MENU_HOT] = {11, 6, 1, 0},
    [C_DIALOG] = {0, 7, 0, 0},
    [C_DIALOG_FOCUS] = {0, 6, 0, 0},
    [C_DIALOG_HOT] = {4, 7, 0, 0},
    [C_DIALOG_TITLE] = {4, 7, 0, 0},
    [C_INPUT] = {0, 6, 0, 0},
    [C_ERROR] = {15, 1, 1, 0},
    [C_ERROR_FOCUS] = {0, 7, 0, 0},
    [C_CMDLINE] = {-1, -1, 0, 0},
    [C_KEYNUM] = {7, 0, 0, 0},
    [C_KEYLABEL] = {0, 6, 0, 0},
    [C_VIEW] = {7, 4, 0, 0},
    [C_VIEW_BOLD] = {15, 4, 1, 0},
    [C_VIEW_STATUS] = {0, 6, 0, 0},
    [C_VIEW_FOUND] = {0, 3, 0, 0},
    [C_EDIT] = {7, 4, 0, 0},
    [C_EDIT_CTRL] = {9, 4, 1, 0},
    [C_EDIT_STATUS] = {0, 6, 0, 0},
    [C_EDIT_FOUND] = {0, 3, 0, 0},
};

static struct pair pairs[C_COUNT];

static void setup_pairs(void)
{
    for (int i = 0; i < C_COUNT; i++) {
        pairs[i] = pairs_color[i];
        if (g_mono) {
            pairs[i].fg = -1;
            pairs[i].bg = -1;
            pairs[i].rev = 0;
            switch (i) {
            case C_CURSOR: case C_CURSOR_MARKED: case C_MENUBAR: case C_MENU_SEL: case C_DIALOG_FOCUS:
            case C_INPUT: case C_KEYLABEL: case C_VIEW_STATUS: case C_EDIT_STATUS: case C_VIEW_FOUND:
            case C_EDIT_FOUND: case C_PANEL_TITLE_ACTIVE: case C_ERROR_FOCUS:
                pairs[i].rev = 1;
                break;
            default:
                break;
            }
        }
    }
}

/* ---------------------------------------------------------------- box glyphs */

static const uint32_t box_utf8[] = {
    0x2500, 0x2502, 0x250C, 0x2510, 0x2514, 0x2518, 0x2550, 0x2551, 0x2554, 0x2557, 0x255A, 0x255D,
    0x2562, 0x255F, 0x2564, 0x2567, 0x2524, 0x251C, 0x25B2, 0x25BC,
};
static const uint32_t box_ascii[] = {
    '-', '|', '+', '+', '+', '+', '=', '|', '+', '+', '+', '+', '+', '+', '+', '+', '+', '+', '^', 'v',
};

uint32_t box_ch(int which)
{
    return g_utf8 ? box_utf8[which] : box_ascii[which];
}

/* ---------------------------------------------------------------- output */

static void out_flush_raw(void)
{
    if (out.len) write_all(STDOUT_FILENO, out.s, out.len);
    out.len = 0;
}

static void get_size(void)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 && ws.ws_col > 0) {
        ROWS = ws.ws_row;
        COLS = ws.ws_col;
    } else {
        const char *l = getenv("LINES"), *c = getenv("COLUMNS");
        if (l && atoi(l) > 0) ROWS = atoi(l);
        if (c && atoi(c) > 0) COLS = atoi(c);
    }
    if (ROWS < 6) ROWS = 6;
    if (COLS < 20) COLS = 20;
    if (ROWS > 1000) ROWS = 1000;
    if (COLS > 1000) COLS = 1000;
}

void scr_invalidate(void)
{
    if (!front) return;
    for (int i = 0; i < buf_rows * buf_cols; i++) {
        front[i].ch = 0xFFFFFFFF;
        front[i].color = 255;
        front[i].width = 255;
    }
    sb_adds(&out, "\x1b[0m\x1b[H\x1b[2J");
}

void term_resize(void)
{
    get_size();
    free(front);
    free(back);
    buf_rows = ROWS;
    buf_cols = COLS;
    front = xcalloc((size_t)ROWS * (size_t)COLS, sizeof(cell_t));
    back = xcalloc((size_t)ROWS * (size_t)COLS, sizeof(cell_t));
    scr_clear(C_DEFAULT);
    scr_invalidate();
}

static void on_winch(int sig)
{
    (void)sig;
    winch_flag = 1;
}

static const char seq_enter[] = "\x1b[?1049h\x1b[?25l\x1b[?7l";
static const char seq_mouse_on[] = "\x1b[?1000h\x1b[?1006h";
static const char seq_leave[] = "\x1b[?1000l\x1b[?1006l\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l";

static void on_fatal(int sig)
{
    if (raw_on) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_tio);
        if (write(STDOUT_FILENO, seq_leave, sizeof seq_leave - 1) < 0) { /* ignore */ }
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void raw_mode(void)
{
    struct termios t = orig_tio;
    t.c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    t.c_oflag &= ~(tcflag_t)OPOST;
    t.c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t.c_cflag &= ~(tcflag_t)(CSIZE | PARENB);
    t.c_cflag |= CS8;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &t);
    raw_on = 1;
    write_all(STDOUT_FILENO, seq_enter, sizeof seq_enter - 1);
    if (g_mouse_on) write_all(STDOUT_FILENO, seq_mouse_on, sizeof seq_mouse_on - 1);
}

int term_init(void)
{
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return -1;
    if (tcgetattr(STDIN_FILENO, &orig_tio) < 0) return -1;
    setup_pairs();

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_winch;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGWINCH, &sa, NULL); /* no SA_RESTART: poll() returns EINTR */
    sa.sa_handler = on_fatal;
    sa.sa_flags = SA_RESETHAND;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGQUIT, &sa, NULL);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    raw_mode();
    term_resize();
    return 0;
}

void term_restore(void)
{
    if (!raw_on) return;
    out_flush_raw();
    write_all(STDOUT_FILENO, seq_leave, sizeof seq_leave - 1);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_tio);
    raw_on = 0;
}

void term_resume(void)
{
    if (raw_on) return;
    raw_mode();
    term_resize();
}

/* ---------------------------------------------------------------- drawing */

static inline cell_t *cell_at(int y, int x)
{
    return &back[y * buf_cols + x];
}

void scr_clear(int color)
{
    for (int i = 0; i < buf_rows * buf_cols; i++) {
        back[i].ch = ' ';
        back[i].color = (uint8_t)color;
        back[i].width = 1;
    }
}

static void put_cell(int y, int x, int color, uint32_t cp, int w)
{
    if (y < 0 || y >= buf_rows || x < 0 || x >= buf_cols) return;
    cell_t *c = cell_at(y, x);
    /* overwriting half of a wide char: blank its other half */
    if (c->width == 0 && x > 0) {
        cell_t *l = cell_at(y, x - 1);
        l->ch = ' ';
        l->width = 1;
    }
    if (c->width == 2 && x + 1 < buf_cols) {
        cell_t *r = cell_at(y, x + 1);
        r->ch = ' ';
        r->width = 1;
    }
    if (w == 2 && x + 1 >= buf_cols) { cp = ' '; w = 1; }
    c->ch = cp;
    c->color = (uint8_t)color;
    c->width = (uint8_t)w;
    if (w == 2) {
        cell_t *r = cell_at(y, x + 1);
        if (r->width == 2 && x + 2 < buf_cols) {
            cell_t *rr = cell_at(y, x + 2);
            rr->ch = ' ';
            rr->width = 1;
        }
        r->ch = 0;
        r->color = (uint8_t)color;
        r->width = 0;
    }
}

void scr_putc(int y, int x, int color, uint32_t cp)
{
    put_cell(y, x, color, cp, 1);
}

void scr_fill(int y, int x, int w, uint32_t ch, int color)
{
    for (int i = 0; i < w; i++) put_cell(y, x + i, color, ch, 1);
}

void scr_set_color(int y, int x, int w, int color)
{
    if (y < 0 || y >= buf_rows) return;
    for (int i = 0; i < w; i++)
        if (x + i >= 0 && x + i < buf_cols) cell_at(y, x + i)->color = (uint8_t)color;
}

int scr_putn(int y, int x, int maxw, int color, const char *s, size_t n)
{
    int used = 0;
    while (n && used < maxw) {
        uint32_t cp;
        int k = utf8_decode(s, n, &cp);
        if (!g_utf8 && cp >= 0x80) { cp = '?'; k = 1; }
        s += k;
        n -= (size_t)k;
        if (cp < 32 || cp == 127 || (cp >= 0x80 && cp < 0xA0)) cp = '?';
        int w = cp_width(cp);
        if (w == 0) continue; /* combining marks are dropped */
        if (used + w > maxw) break;
        put_cell(y, x + used, color, cp, w);
        used += w;
    }
    return used;
}

int scr_put(int y, int x, int maxw, int color, const char *s)
{
    return scr_putn(y, x, maxw, color, s, strlen(s));
}

int scr_printf(int y, int x, int maxw, int color, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return scr_put(y, x, maxw, color, buf);
}

void scr_hline(int y, int x, int w, int color, int dbl)
{
    scr_fill(y, x, w, box_ch(dbl ? BX_DH : BX_H), color);
}

void scr_box(int y, int x, int h, int w, int color, int dbl)
{
    if (h < 2 || w < 2) return;
    uint32_t hz = box_ch(dbl ? BX_DH : BX_H), vt = box_ch(dbl ? BX_DV : BX_V);
    put_cell(y, x, color, box_ch(dbl ? BX_DTL : BX_TL), 1);
    put_cell(y, x + w - 1, color, box_ch(dbl ? BX_DTR : BX_TR), 1);
    put_cell(y + h - 1, x, color, box_ch(dbl ? BX_DBL : BX_BL), 1);
    put_cell(y + h - 1, x + w - 1, color, box_ch(dbl ? BX_DBR : BX_BR), 1);
    for (int i = 1; i < w - 1; i++) {
        put_cell(y, x + i, color, hz, 1);
        put_cell(y + h - 1, x + i, color, hz, 1);
    }
    for (int i = 1; i < h - 1; i++) {
        put_cell(y + i, x, color, vt, 1);
        put_cell(y + i, x + w - 1, color, vt, 1);
    }
}

void scr_shadow(int y, int x, int h, int w)
{
    /* darken the cells right of and below a window */
    for (int i = 1; i <= h; i++)
        for (int j = 0; j < 2; j++)
            if (y + i < buf_rows && x + w + j < buf_cols) cell_at(y + i, x + w + j)->color = C_KEYNUM;
    if (y + h < buf_rows)
        for (int j = 2; j < w + 2; j++)
            if (x + j < buf_cols) cell_at(y + h, x + j)->color = C_KEYNUM;
}

void scr_cursor(int y, int x)
{
    cur_y = y;
    cur_x = x;
}

static void emit_color(int color)
{
    const struct pair *p = &pairs[color];
    sb_adds(&out, "\x1b[0");
    if (p->bold) sb_adds(&out, ";1");
    if (p->rev) sb_adds(&out, ";7");
    if (p->fg >= 0) sb_printf(&out, ";%d", p->fg < 8 ? 30 + p->fg : 90 + p->fg - 8);
    if (p->bg >= 0) sb_printf(&out, ";%d", p->bg < 8 ? 40 + p->bg : 100 + p->bg - 8);
    sb_addc(&out, 'm');
}

void scr_flush(void)
{
    int ty = -1, tx = -1, tcolor = -1;
    sb_adds(&out, "\x1b[?25l");
    for (int y = 0; y < buf_rows; y++) {
        for (int x = 0; x < buf_cols; x++) {
            cell_t *b = &back[y * buf_cols + x], *f = &front[y * buf_cols + x];
            if (b->width == 0) {
                *f = *b;
                continue;
            }
            int wide_changed = b->width == 2 && x + 1 < buf_cols &&
                               memcmp(&back[y * buf_cols + x + 1], &front[y * buf_cols + x + 1], sizeof(cell_t));
            if (b->ch == f->ch && b->color == f->color && b->width == f->width && !wide_changed) continue;
            if (ty != y || tx != x) sb_printf(&out, "\x1b[%d;%dH", y + 1, x + 1);
            if (tcolor != b->color) {
                emit_color(b->color);
                tcolor = b->color;
            }
            char u[4];
            uint32_t cp = b->ch;
            if (!g_utf8 && cp >= 0x80) cp = '?';
            sb_add(&out, u, (size_t)utf8_encode(cp, u));
            *f = *b;
            ty = y;
            tx = x + b->width;
        }
    }
    sb_adds(&out, "\x1b[0m");
    if (cur_y >= 0 && cur_y < buf_rows && cur_x >= 0 && cur_x < buf_cols)
        sb_printf(&out, "\x1b[%d;%dH\x1b[?25h", cur_y + 1, cur_x + 1);
    out_flush_raw();
}

/* ---------------------------------------------------------------- input */

static unsigned char ibuf[4096];
static size_t ilen, ipos;
static long long last_click_ms;
static int last_click_x = -1, last_click_y = -1;

static int fill_input(int timeout_ms)
{
    if (ipos > 0) {
        memmove(ibuf, ibuf + ipos, ilen - ipos);
        ilen -= ipos;
        ipos = 0;
    }
    if (ilen == sizeof ibuf) return 1;
    struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN};
    int r = poll(&pfd, 1, timeout_ms);
    if (r <= 0) return r; /* 0 timeout, -1 EINTR */
    ssize_t n = read(STDIN_FILENO, ibuf + ilen, sizeof ibuf - ilen);
    if (n <= 0) {
        if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
            /* terminal gone */
            term_restore();
            _exit(1);
        }
        return -1;
    }
    ilen += (size_t)n;
    return 1;
}

int key_pending(void)
{
    if (ipos < ilen) return 1;
    struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN};
    return poll(&pfd, 1, 0) > 0;
}

/* ensure at least n bytes after ipos, waiting a little for the rest of a sequence */
static int need(size_t n)
{
    int tries = 0;
    while (ilen - ipos < n) {
        if (fill_input(tries ? 25 : 60) <= 0) {
            if (++tries > 2) return 0;
        }
    }
    return 1;
}

static int fkey_tilde(int n)
{
    switch (n) {
    case 1: case 7: return KEY_HOME;
    case 2: return KEY_INS;
    case 3: return KEY_DEL;
    case 4: case 8: return KEY_END;
    case 5: return KEY_PGUP;
    case 6: return KEY_PGDN;
    case 11: return KEY_F(1);
    case 12: return KEY_F(2);
    case 13: return KEY_F(3);
    case 14: return KEY_F(4);
    case 15: return KEY_F(5);
    case 17: return KEY_F(6);
    case 18: return KEY_F(7);
    case 19: return KEY_F(8);
    case 20: return KEY_F(9);
    case 21: return KEY_F(10);
    case 23: return KEY_F(11);
    case 24: return KEY_F(12);
    case 25: return KEY_F(13);
    case 26: return KEY_F(14);
    case 28: return KEY_F(15);
    case 29: return KEY_F(16);
    case 31: return KEY_F(17);
    case 32: return KEY_F(18);
    case 33: return KEY_F(19);
    case 34: return KEY_F(20);
    default: return KEY_NONE;
    }
}

static int apply_mod(int key, int mod)
{
    /* mod: 2 shift, 3 alt, 5 ctrl */
    if (mod == 2 && key >= KEY_F(1) && key <= KEY_F(10)) return key + 10;
    if (mod >= 5) {
        switch (key) {
        case KEY_HOME: return KEY_CTRL_HOME;
        case KEY_END: return KEY_CTRL_END;
        case KEY_PGUP: return KEY_CTRL_PGUP;
        case KEY_PGDN: return KEY_CTRL_PGDN;
        case KEY_LEFT: return KEY_CTRL_LEFT;
        case KEY_RIGHT: return KEY_CTRL_RIGHT;
        default: break;
        }
    }
    return key;
}

static int parse_csi(void)
{
    /* ibuf[ipos] == ESC, ibuf[ipos+1] == '['. Offsets are relative to ipos because
     * need() may compact the buffer while a sequence is being read. */
#define B(r) ibuf[ipos + (r)]
    size_t r = 2;
    if (!need(3)) { ipos += 2; return KEY_ALT('['); }
    if (B(r) == '[') { /* linux console F1-F5: ESC [ [ A..E */
        if (!need(4)) { ipos = ilen; return KEY_NONE; }
        int c = B(r + 1);
        ipos += r + 2;
        if (c >= 'A' && c <= 'E') return KEY_F(c - 'A' + 1);
        return KEY_NONE;
    }
    int mouse = B(r) == '<';
    if (mouse) r++;
    int params[4] = {0, 0, 0, 0}, np = 0, have = 0;
    for (;;) {
        if (!need(r + 1)) { ipos = ilen; return KEY_NONE; }
        unsigned char c = B(r);
        r++;
        if (c >= '0' && c <= '9') {
            int i = np < 4 ? np : 3;
            if (params[i] < 100000) params[i] = params[i] * 10 + (c - '0');
            have = 1;
        } else if (c == ';') {
            if (np < 3) np++;
        } else if (c >= 0x40 && c <= 0x7E) {
            if (have || np) np++;
            if (mouse && (c == 'M' || c == 'm')) {
                ipos += r;
                int b = params[0];
                g_mouse.x = params[1] - 1;
                g_mouse.y = params[2] - 1;
                g_mouse.press = c == 'M';
                g_mouse.dbl = 0;
                if (b & 32) return KEY_NONE; /* motion */
                g_mouse.button = (b & 64) ? 64 + (b & 1) : (b & 3);
                if (g_mouse.press && g_mouse.button == 0) {
                    long long t = now_ms();
                    if (t - last_click_ms < 400 && g_mouse.x == last_click_x && g_mouse.y == last_click_y) {
                        g_mouse.dbl = 1;
                        last_click_ms = 0;
                    } else {
                        last_click_ms = t;
                    }
                    last_click_x = g_mouse.x;
                    last_click_y = g_mouse.y;
                }
                return KEY_MOUSE;
            }
            if (c == 'M' && !have) { /* X10 mouse: ESC [ M b x y, unsupported, swallow */
                if (need(r + 3)) ipos += r + 3;
                else ipos = ilen;
                return KEY_NONE;
            }
            ipos += r;
            int mod = np >= 2 ? params[1] : 0;
            switch (c) {
            case 'A': return apply_mod(KEY_UP, mod);
            case 'B': return apply_mod(KEY_DOWN, mod);
            case 'C': return apply_mod(KEY_RIGHT, mod);
            case 'D': return apply_mod(KEY_LEFT, mod);
            case 'H': return apply_mod(KEY_HOME, mod);
            case 'F': return apply_mod(KEY_END, mod);
            case 'P': return apply_mod(KEY_F(1), mod);
            case 'Q': return apply_mod(KEY_F(2), mod);
            case 'R': return apply_mod(KEY_F(3), mod);
            case 'S': return apply_mod(KEY_F(4), mod);
            case 'Z': return KEY_SHIFT_TAB;
            case '~': return apply_mod(fkey_tilde(params[0]), mod);
            default: return KEY_NONE;
            }
        } else if (c < 0x20 || c > 0x7E) {
            ipos += r; /* garbage */
            return KEY_NONE;
        }
        if (r > 32) { ipos += r; return KEY_NONE; }
    }
#undef B
}

static int parse_key(void)
{
    unsigned char c = ibuf[ipos];
    if (c == 0x1b) {
        if (ilen - ipos < 2) {
            /* lone ESC, or the start of a sequence still in flight */
            if (fill_input(40) <= 0 || ilen - ipos < 2) {
                ipos++;
                return KEY_ESC;
            }
        }
        unsigned char n = ibuf[ipos + 1];
        if (n == '[') return parse_csi();
        if (n == 'O') {
            if (!need(3)) { ipos += 2; return KEY_ALT('O'); }
            unsigned char f = ibuf[ipos + 2];
            ipos += 3;
            switch (f) {
            case 'A': return KEY_UP;
            case 'B': return KEY_DOWN;
            case 'C': return KEY_RIGHT;
            case 'D': return KEY_LEFT;
            case 'H': return KEY_HOME;
            case 'F': return KEY_END;
            case 'P': return KEY_F(1);
            case 'Q': return KEY_F(2);
            case 'R': return KEY_F(3);
            case 'S': return KEY_F(4);
            case 'M': return KEY_ENTER;
            default: return KEY_NONE;
            }
        }
        if (n == 0x1b) { ipos++; return KEY_ESC; }
        ipos += 2;
        if (n == 10) n = 13;
        return KEY_ALT(n);
    }
    if (c < 0x80) {
        ipos++;
        if (c == 10) return KEY_ENTER;
        if (c == 8) return KEY_BACKSPACE;
        return c;
    }
    /* UTF-8 sequence */
    int len = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
    if (len > 1) need((size_t)len);
    uint32_t cp;
    int k = utf8_decode((const char *)ibuf + ipos, ilen - ipos, &cp);
    ipos += (size_t)k;
    return (int)cp;
}

int key_read(int timeout_ms)
{
    for (;;) {
        if (winch_flag) {
            winch_flag = 0;
            term_resize();
            return KEY_RESIZE;
        }
        if (ipos < ilen) {
            int k = parse_key();
            if (k != KEY_NONE) return k;
            continue;
        }
        int r = fill_input(timeout_ms);
        if (r == 0) return KEY_NONE;
        if (r < 0) {
            if (winch_flag) continue;
            if (timeout_ms >= 0) return KEY_NONE;
        }
    }
}

void term_wait_key(void)
{
    struct termios t = orig_tio;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &t);
    unsigned char c;
    while (read(STDIN_FILENO, &c, 1) < 0 && errno == EINTR) {}
    /* swallow the rest of an escape sequence */
    struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN};
    while (poll(&pfd, 1, 30) > 0) {
        unsigned char junk[64];
        if (read(STDIN_FILENO, junk, sizeof junk) <= 0) break;
    }
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_tio);
}
