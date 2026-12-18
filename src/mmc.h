/* mmc - mini midnight commander: a static, dependency-free two-panel file manager.
 * Shared declarations for all modules. */
#ifndef MMC_H
#define MMC_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef __APPLE__ /* macOS names the POSIX.1-2008 timespec members differently */
#define st_atim st_atimespec
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec
#endif

#ifndef MMC_VERSION
#define MMC_VERSION "dev"
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

/* ------------------------------------------------------------------ util.c */
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t sz);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

typedef struct {
    char *s;
    size_t len, cap;
} strbuf_t;
void sb_add(strbuf_t *b, const char *s, size_t n);
void sb_adds(strbuf_t *b, const char *s);
void sb_addc(strbuf_t *b, char c);
void sb_printf(strbuf_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void sb_free(strbuf_t *b);

int utf8_decode(const char *s, size_t n, uint32_t *cp); /* bytes used (>=1); invalid -> cp=0xFFFD, 1 */
int utf8_encode(uint32_t cp, char *out);                /* bytes written (1..4) */
int cp_width(uint32_t cp);                              /* 0, 1 or 2 columns */
int str_width(const char *s);                           /* display width of a UTF-8 string */
size_t utf8_prev(const char *s, size_t pos);            /* start of the codepoint before pos */
size_t utf8_next(const char *s, size_t len, size_t pos);

void path_join(char *out, size_t outsz, const char *dir, const char *name);
const char *path_base(const char *p);
void path_parent(char *p); /* in place, "/a/b" -> "/a", "/a" -> "/" */
int path_normalize(char *out, size_t outsz, const char *base, const char *p); /* absolute, no . / .. */
int path_is_inside(const char *dir, const char *sub); /* sub == dir or below it */
void path_tilde(char *out, size_t outsz, const char *p); /* $HOME -> ~ for display */

void fmt_size(char *out, size_t outsz, unsigned long long n, int width); /* fits in width */
void fmt_size_human(char *out, size_t outsz, unsigned long long n);
void fmt_time(char *out, size_t outsz, time_t t);
void fmt_mode(char *out, mode_t m); /* "drwxr-xr-x", needs 11 bytes */
const char *user_name(uid_t uid);
const char *group_name(gid_t gid);
int str_icase_prefix(const char *s, const char *prefix);
const char *mem_icase_find(const char *hay, size_t hn, const char *needle, size_t nn);
const char *home_dir(void);
char *shell_quote(const char *s); /* single-quoted for /bin/sh */
int write_all(int fd, const void *buf, size_t n);
long long now_ms(void);

/* ------------------------------------------------------------------ term.c */
enum {
    KEY_NONE = -1,
    KEY_TAB = 9,
    KEY_ENTER = 13,
    KEY_ESC = 27,
    KEY_BACKSPACE = 127,
    KEY_SPECIAL = 0x200000,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PGUP,
    KEY_PGDN,
    KEY_INS,
    KEY_DEL,
    KEY_CTRL_HOME,
    KEY_CTRL_END,
    KEY_CTRL_PGUP,
    KEY_CTRL_PGDN,
    KEY_CTRL_LEFT,
    KEY_CTRL_RIGHT,
    KEY_SHIFT_TAB,
    KEY_RESIZE,
    KEY_MOUSE,
    KEY_F1 = 0x200100, /* F1..F20; Shift-F1..F10 arrive as F11..F20 */
};
#define KEY_F(n) (KEY_F1 + (n) - 1)
#define KEY_ALT_FLAG 0x400000
#define KEY_ALT(c) (KEY_ALT_FLAG | (c))
#define CTRL(c) ((c) & 0x1f)

typedef struct {
    int button; /* 0 left, 1 middle, 2 right, 64 wheel up, 65 wheel down */
    int x, y;   /* 0-based */
    int press;  /* 1 press, 0 release */
    int dbl;    /* double click */
} mouse_ev_t;
extern mouse_ev_t g_mouse;

/* colour slots */
enum {
    C_DEFAULT,
    C_PANEL,
    C_PANEL_DIR,
    C_PANEL_EXE,
    C_PANEL_LINK,
    C_PANEL_SPECIAL,
    C_PANEL_STALE,
    C_PANEL_HEADER,
    C_PANEL_MARKED,
    C_CURSOR,
    C_CURSOR_MARKED,
    C_PANEL_TITLE_ACTIVE,
    C_MENUBAR,
    C_MENU,
    C_MENU_SEL,
    C_MENU_HOT,
    C_DIALOG,
    C_DIALOG_FOCUS,
    C_DIALOG_HOT,
    C_DIALOG_TITLE,
    C_INPUT,
    C_ERROR,
    C_ERROR_FOCUS,
    C_CMDLINE,
    C_KEYNUM,
    C_KEYLABEL,
    C_VIEW,
    C_VIEW_BOLD,
    C_VIEW_STATUS,
    C_VIEW_FOUND,
    C_EDIT,
    C_EDIT_CTRL,
    C_EDIT_STATUS,
    C_EDIT_FOUND,
    C_COUNT
};

extern int ROWS, COLS;
extern int g_utf8;      /* terminal speaks UTF-8 (box drawing + names) */
extern int g_mouse_on;  /* mouse reporting wanted */
extern int g_mono;      /* black & white */

int term_init(void);
void term_restore(void);           /* leave raw mode / alt screen (for running commands) */
void term_resume(void);            /* back into raw mode / alt screen, full redraw */
void term_resize(void);            /* re-read size, reallocate buffers */
void term_wait_key(void);          /* in cooked mode: wait for one key press */
int key_read(int timeout_ms);      /* KEY_NONE on timeout */
int key_pending(void);             /* input waiting? */
void scr_clear(int color);
void scr_fill(int y, int x, int w, uint32_t ch, int color);
int scr_put(int y, int x, int maxw, int color, const char *s);       /* returns columns used */
int scr_putn(int y, int x, int maxw, int color, const char *s, size_t n);
void scr_putc(int y, int x, int color, uint32_t cp);
int scr_printf(int y, int x, int maxw, int color, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
void scr_box(int y, int x, int h, int w, int color, int dbl);
void scr_hline(int y, int x, int w, int color, int dbl);
void scr_cursor(int y, int x); /* y < 0 hides */
void scr_flush(void);
void scr_invalidate(void); /* force full repaint on next flush */
void scr_set_color(int y, int x, int w, int color);
void scr_shadow(int y, int x, int h, int w);

/* box drawing glyph indices */
enum { BX_H, BX_V, BX_TL, BX_TR, BX_BL, BX_BR, BX_DH, BX_DV, BX_DTL, BX_DTR, BX_DBL, BX_DBR,
       BX_DV_HL, BX_DV_HR, BX_DH_VT, BX_DH_VB, BX_V_HL, BX_V_HR, BX_ARROW_UP, BX_ARROW_DN };
uint32_t box_ch(int which);

/* ------------------------------------------------------------------ ui.c */
typedef void (*redraw_fn)(void);
extern redraw_fn g_redraw_bg; /* repaints whatever is behind a dialog */
void ui_redraw_bg(void);

int dlg_message(const char *title, const char *msg, const char *buttons, int error);
/* buttons is "Yes|No|Cancel"; '&' marks hotkey letter; returns index or -1 on Esc */
int dlg_confirm(const char *title, const char *msg);           /* 1 yes */
void dlg_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void dlg_info(const char *title, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
char *dlg_input(const char *title, const char *prompt, const char *initial); /* NULL on cancel */
int dlg_list(const char *title, const char **items, int n, int initial);     /* index or -1 */
void dlg_draw_frame(int y, int x, int h, int w, const char *title, int color);
void draw_keybar(const char *const labels[10]);
int keybar_hit(int x); /* F-key number under column x of the key bar, or 0 */

/* single-line editor used by dialogs and the command line */
typedef struct {
    char *buf;
    size_t len, cap;
    size_t pos;    /* byte offset of the cursor */
    int scroll;    /* first visible column */
} lineedit_t;
void le_init(lineedit_t *le, const char *s);
void le_free(lineedit_t *le);
void le_set(lineedit_t *le, const char *s);
void le_insert(lineedit_t *le, const char *s);
int le_key(lineedit_t *le, int key); /* 1 if handled */
void le_draw(lineedit_t *le, int y, int x, int w, int color, int show_cursor);

/* progress window for long operations */
typedef struct {
    const char *title;
    long long last_draw;
    int aborted;
} progress_t;
void progress_begin(progress_t *p, const char *title);
int progress_update(progress_t *p, const char *line1, const char *line2,
                    unsigned long long done, unsigned long long total,
                    unsigned long long file_done, unsigned long long file_total); /* 1 = abort */
void progress_end(progress_t *p);

/* ------------------------------------------------------------------ panel.c */
typedef struct {
    char *name;
    struct stat st;     /* lstat */
    mode_t tmode;       /* target mode for symlinks (0 if broken) */
    unsigned char marked;
    unsigned char is_dir; /* directory or symlink to directory */
    long long dirsize;  /* computed size (Ctrl-Space), -1 if not computed */
} fentry_t;

enum { SORT_NAME, SORT_EXT, SORT_SIZE, SORT_MTIME, SORT_NONE, SORT_COUNT };
enum { VIEW_FULL, VIEW_BRIEF, VIEW_LONG, VIEW_COUNT };

typedef struct {
    char cwd[PATH_MAX];
    fentry_t *e;
    int n, cap;
    int cur, top;
    int sort, reverse;
    int view;
    int nmarked;
    unsigned long long marked_bytes;
    char *filter; /* glob filter or NULL */
    int x, y, w, h; /* outer box */
    char err[128];
} panel_t;

extern int g_show_hidden;
extern int g_dirs_first;

int panel_load(panel_t *p, const char *dir, const char *select_name);
void panel_reload(panel_t *p);
void panel_free(panel_t *p);
void panel_draw(panel_t *p, int active);
void panel_move(panel_t *p, int delta);
void panel_set_cur(panel_t *p, int idx);
void panel_select_name(panel_t *p, const char *name);
int panel_rows(const panel_t *p); /* visible entry rows */
int panel_cols(const panel_t *p); /* columns (brief mode 2) */
fentry_t *panel_current(panel_t *p);
void panel_toggle_mark(panel_t *p, int idx);
void panel_mark_glob(panel_t *p, const char *glob, int mark);
void panel_invert_marks(panel_t *p);
void panel_recount(panel_t *p);
int panel_hit(panel_t *p, int y, int x); /* entry index at screen pos or -1 */
void panel_sort(panel_t *p);
char panel_type_char(const fentry_t *e);
int panel_entry_color(const fentry_t *e);

/* ------------------------------------------------------------------ fileops.c */
int op_copy(panel_t *src, panel_t *dst, int move);
int op_delete(panel_t *p);
int op_mkdir(panel_t *p);
int op_rename_inplace(panel_t *p);
int op_chmod(panel_t *p);
int op_chown(panel_t *p);
int op_symlink(panel_t *src, panel_t *dst);
void op_dirsize(panel_t *p);
long long dir_total_size(const char *path, int *aborted);

/* ------------------------------------------------------------------ viewer.c / editor.c */
void viewer_run(const char *path);
void viewer_run_text(const char *title, const char *text, size_t len);
int editor_run(const char *path); /* 1 if the file was saved */

/* ------------------------------------------------------------------ find.c */
int find_run(const char *start, char *out_path, size_t outsz); /* 1 = jump to out_path */
void compare_dirs(panel_t *a, panel_t *b);

/* ------------------------------------------------------------------ main.c */
void run_command(const char *cwd, const char *cmd, int pause); /* outside the UI */
extern const char *g_help_text;

#endif
