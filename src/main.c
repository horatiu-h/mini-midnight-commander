/* main.c - mmc entry point: layout, key dispatch, menus, command line and shell integration */
#include "mmc.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

static panel_t panels[2];
static int active;
static lineedit_t cmd;
static char *last_dir_file;     /* -P: write the last directory here on exit */
static int quit_flag;

/* quick search state */
static int qs_on;
static char qs[256];

/* histories */
#define HIST_MAX 50
static char *dir_hist[HIST_MAX];
static int ndir_hist;
static char *cmd_hist[HIST_MAX];
static int ncmd_hist, cmd_hist_pos;
static char prev_dir[PATH_MAX];

#define ACTIVE (&panels[active])
#define OTHER (&panels[!active])

enum {
    A_NONE, A_HELP, A_USERMENU, A_VIEW, A_EDIT, A_NEWFILE, A_COPY, A_MOVE, A_RENAME, A_MKDIR, A_DELETE,
    A_CHMOD, A_CHOWN, A_SYMLINK, A_SELECT, A_UNSELECT, A_INVERT, A_QUIT, A_FIND, A_SHELL, A_COMPARE,
    A_DIRSIZE, A_SWAP, A_RELOAD, A_HIDDEN, A_DIRSFIRST, A_MOUSE, A_SORT, A_FILTER, A_VIEW_FULL,
    A_VIEW_BRIEF, A_VIEW_LONG, A_DIRHIST, A_CMDHIST, A_SAMEDIR, A_OTHERDIR, A_QUICKCD, A_ABOUT, A_MENU,
    A_QSEARCH,
};

/* ---------------------------------------------------------------- history */

static void hist_add(char **v, int *n, const char *s)
{
    for (int i = 0; i < *n; i++)
        if (!strcmp(v[i], s)) {
            char *t = v[i];
            memmove(&v[i], &v[i + 1], (size_t)(*n - i - 1) * sizeof *v);
            v[*n - 1] = t;
            return;
        }
    if (*n == HIST_MAX) {
        free(v[0]);
        memmove(&v[0], &v[1], (size_t)(HIST_MAX - 1) * sizeof *v);
        (*n)--;
    }
    v[(*n)++] = xstrdup(s);
}

/* ---------------------------------------------------------------- layout */

static void layout(void)
{
    int h = ROWS - 3;
    int lw = COLS / 2;
    /* a long listing needs the room: the active panel takes the whole width */
    if (ACTIVE->view == VIEW_LONG) {
        panel_t *p = ACTIVE, *o = OTHER;
        p->x = 0; p->y = 1; p->w = COLS; p->h = h;
        o->x = 0; o->y = 1; o->w = COLS; o->h = h;
        for (int i = 0; i < 2; i++) panel_set_cur(&panels[i], panels[i].cur);
        return;
    }
    panels[0].x = 0;
    panels[0].y = 1;
    panels[0].w = lw;
    panels[0].h = h;
    panels[1].x = lw;
    panels[1].y = 1;
    panels[1].w = COLS - lw;
    panels[1].h = h;
    for (int i = 0; i < 2; i++) panel_set_cur(&panels[i], panels[i].cur);
}

static const char *menu_names[] = {"Left", "File", "Command", "Options", "Right"};

static int menu_x(int i)
{
    int x = 2;
    for (int k = 0; k < i; k++) x += (int)strlen(menu_names[k]) + 4;
    return x;
}

static void build_prompt(char *out, size_t outsz)
{
    char host[64] = "";
    gethostname(host, sizeof host - 1);
    host[sizeof host - 1] = 0;
    char *dot = strchr(host, '.');
    if (dot) *dot = 0;
    const char *user = getenv("USER");
    if (!user || !*user) user = user_name(getuid());
    char d[PATH_MAX];
    path_tilde(d, sizeof d, ACTIVE->cwd);
    snprintf(out, outsz, "%s@%s:%s%s ", user, host, d, geteuid() == 0 ? "#" : "$");
}

static void draw_main(void)
{
    layout();
    scr_clear(C_DEFAULT);
    /* menu bar */
    scr_fill(0, 0, COLS, ' ', C_MENUBAR);
    for (int i = 0; i < 5; i++) scr_put(0, menu_x(i), COLS, C_MENUBAR, menu_names[i]);
    char ver[64];
    snprintf(ver, sizeof ver, "mmc %s", MMC_VERSION);
    int vw = (int)strlen(ver);
    if (COLS > menu_x(5) + vw + 2) scr_put(0, COLS - vw - 1, vw, C_MENUBAR, ver);

    if (ACTIVE->view == VIEW_LONG) {
        panel_draw(ACTIVE, 1);
    } else {
        panel_draw(&panels[0], active == 0);
        panel_draw(&panels[1], active == 1);
    }

    if (qs_on) {
        panel_t *p = ACTIVE;
        int y = p->y + p->h - 2;
        scr_fill(y, p->x + 1, p->w - 2, ' ', C_INPUT);
        scr_printf(y, p->x + 1, p->w - 2, C_INPUT, "Search: %s", qs);
    }

    /* command line */
    char prompt[PATH_MAX + 128];
    build_prompt(prompt, sizeof prompt);
    int y = ROWS - 2;
    scr_fill(y, 0, COLS, ' ', C_CMDLINE);
    int pw = str_width(prompt);
    if (pw > COLS / 2) {
        /* long path: keep the end of the prompt */
        const char *t = prompt;
        while (*t && str_width(t) > COLS / 2 - 3) do t++; while (((unsigned char)*t & 0xC0) == 0x80);
        scr_put(y, 0, 3, C_CMDLINE, "...");
        scr_put(y, 3, COLS / 2, C_CMDLINE, t);
        pw = str_width(t) + 3;
    } else {
        scr_put(y, 0, pw, C_CMDLINE, prompt);
    }
    le_draw(&cmd, y, pw, COLS - pw, C_CMDLINE, !qs_on);
    if (qs_on) {
        panel_t *p = ACTIVE;
        scr_cursor(p->y + p->h - 2, p->x + 9 + str_width(qs));
    }

    static const char *const keys[10] = {"Help", "Menu", "View", "Edit", "Copy",
                                         "RenMov", "Mkdir", "Delete", "PullDn", "Quit"};
    draw_keybar(keys);
}

/* ---------------------------------------------------------------- running commands */

void run_command(const char *cwd, const char *command, int pause)
{
    term_restore();
    if (command) {
        if (write_all(STDOUT_FILENO, "\r\n", 2) != 0) { /* ignore */ }
    }
    struct sigaction ign, old_int, old_quit;
    memset(&ign, 0, sizeof ign);
    ign.sa_handler = SIG_IGN;
    sigemptyset(&ign.sa_mask);
    sigaction(SIGINT, &ign, &old_int);
    sigaction(SIGQUIT, &ign, &old_quit);

    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGPIPE, SIG_DFL); /* ignored dispositions survive exec */
        signal(SIGTERM, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        if (chdir(cwd) != 0) { /* run where we are */ }
        setenv("PWD", cwd, 1);
        const char *sh = getenv("SHELL");
        if (!sh || !*sh || access(sh, X_OK) != 0) sh = "/bin/sh";
        if (command) {
            execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        } else {
            const char *b = path_base(sh);
            execl(sh, b, "-i", (char *)NULL);
            execl("/bin/sh", "sh", "-i", (char *)NULL);
        }
        _exit(127);
    }
    int status = 0;
    if (pid > 0) {
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGQUIT, &old_quit, NULL);
    if (pid < 0) {
        fprintf(stderr, "mmc: fork failed: %s\n", strerror(errno));
    }
    if (pause) {
        if (pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) != 0)
            printf("\n[exit status %d] ", WEXITSTATUS(status));
        else if (pid > 0 && WIFSIGNALED(status))
            printf("\n[killed by signal %d] ", WTERMSIG(status));
        printf("\nPress any key to return to mmc...");
        fflush(stdout);
        term_wait_key();
    }
    term_resume();
}

/* ---------------------------------------------------------------- navigation */

static void panel_chdir(panel_t *p, const char *path, const char *select)
{
    char full[PATH_MAX];
    if (path_normalize(full, sizeof full, p->cwd, path) != 0) {
        dlg_error("Path too long");
        return;
    }
    char old[PATH_MAX];
    snprintf(old, sizeof old, "%s", p->cwd);
    char *filter = p->filter;
    p->filter = NULL; /* a filter applies to one directory */
    if (panel_load(p, full, select) != 0) {
        p->filter = filter;
        dlg_error("Cannot change directory to\n%s\n%s", full, p->err);
        p->err[0] = 0;
        return;
    }
    free(filter);
    if (strcmp(old, full) != 0) snprintf(prev_dir, sizeof prev_dir, "%s", old);
    hist_add(dir_hist, &ndir_hist, full);
}

static void go_parent(panel_t *p)
{
    if (!strcmp(p->cwd, "/")) return;
    char name[NAME_MAX + 1];
    snprintf(name, sizeof name, "%s", path_base(p->cwd));
    panel_chdir(p, "..", name);
}

static int is_executable(const fentry_t *e)
{
    return S_ISREG(e->tmode) && (e->tmode & (S_IXUSR | S_IXGRP | S_IXOTH));
}

static void enter_entry(panel_t *p)
{
    fentry_t *e = panel_current(p);
    if (!e) return;
    if (!strcmp(e->name, "..")) { go_parent(p); return; }
    if (e->is_dir) {
        char *n = xstrdup(e->name);
        panel_chdir(p, n, NULL);
        free(n);
        return;
    }
    char full[PATH_MAX];
    path_join(full, sizeof full, p->cwd, e->name);
    if (is_executable(e)) {
        char *q = shell_quote(e->name);
        char *c = xasprintf("./%s", q);
        free(q);
        run_command(p->cwd, c, 1);
        hist_add(cmd_hist, &ncmd_hist, c);
        free(c);
        panel_reload(&panels[0]);
        panel_reload(&panels[1]);
        return;
    }
    viewer_run(full);
}

static void view_current(panel_t *p)
{
    fentry_t *e = panel_current(p);
    if (!e) return;
    if (e->is_dir) { enter_entry(p); return; }
    char full[PATH_MAX];
    path_join(full, sizeof full, p->cwd, e->name);
    viewer_run(full);
}

static void edit_path(const char *full)
{
    const char *ext = getenv("MMC_EDITOR");
    if (ext && *ext) {
        char *q = shell_quote(full);
        char *c = xasprintf("%s %s", ext, q);
        run_command(ACTIVE->cwd, c, 0);
        free(c);
        free(q);
    } else {
        editor_run(full);
    }
    panel_reload(&panels[0]);
    panel_reload(&panels[1]);
}

static void edit_current(panel_t *p)
{
    fentry_t *e = panel_current(p);
    if (!e || e->is_dir) return;
    char full[PATH_MAX];
    path_join(full, sizeof full, p->cwd, e->name);
    edit_path(full);
}

static void new_file(panel_t *p)
{
    char *name = dlg_input("New file", "Name of the file to create and edit:", "");
    if (!name || !*name) { free(name); return; }
    char full[PATH_MAX];
    if (path_normalize(full, sizeof full, p->cwd, name) == 0) {
        edit_path(full);
        if (!strchr(name, '/')) panel_select_name(p, name);
    }
    free(name);
}

/* ---------------------------------------------------------------- command line */

static void insert_name_into_cmdline(int fullpath)
{
    fentry_t *e = panel_current(ACTIVE);
    if (!e) return;
    char full[PATH_MAX];
    if (fullpath) path_join(full, sizeof full, ACTIVE->cwd, e->name);
    else snprintf(full, sizeof full, "%s", e->name);
    int plain = 1;
    for (const char *s = full; *s; s++) {
        char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              strchr("._-+/,:@%", c) || (unsigned char)c >= 0x80)) {
            plain = 0;
            break;
        }
    }
    char *q = plain ? xstrdup(full) : shell_quote(full);
    if (cmd.pos > 0 && cmd.buf[cmd.pos - 1] != ' ') le_insert(&cmd, " ");
    le_insert(&cmd, q);
    le_insert(&cmd, " ");
    free(q);
}

static void execute_cmdline(void)
{
    char *line = xstrdup(cmd.buf);
    le_set(&cmd, "");
    char *s = line;
    while (*s == ' ' || *s == '\t') s++;
    size_t l = strlen(s);
    while (l && (s[l - 1] == ' ' || s[l - 1] == '\t')) s[--l] = 0;
    if (!*s) { free(line); return; }
    hist_add(cmd_hist, &ncmd_hist, s);
    cmd_hist_pos = ncmd_hist;
    if (!strcmp(s, "cd") || !strncmp(s, "cd ", 3) || !strncmp(s, "cd\t", 3)) {
        char *arg = s + 2;
        while (*arg == ' ' || *arg == '\t') arg++;
        /* strip simple quotes */
        size_t al = strlen(arg);
        if (al >= 2 && (arg[0] == '\'' || arg[0] == '"') && arg[al - 1] == arg[0]) {
            arg[al - 1] = 0;
            arg++;
        }
        if (!*arg) panel_chdir(ACTIVE, home_dir(), NULL);
        else if (!strcmp(arg, "-")) {
            if (prev_dir[0]) {
                char d[PATH_MAX];
                snprintf(d, sizeof d, "%s", prev_dir);
                panel_chdir(ACTIVE, d, NULL);
            }
        } else panel_chdir(ACTIVE, arg, NULL);
        free(line);
        return;
    }
    if (!strcmp(s, "exit")) {
        quit_flag = 1;
        free(line);
        return;
    }
    run_command(ACTIVE->cwd, s, 1);
    free(line);
    panel_reload(&panels[0]);
    panel_reload(&panels[1]);
}

/* ---------------------------------------------------------------- dialogs for actions */

static void sort_dialog(panel_t *p)
{
    const char *items[] = {"Name", "Extension", "Size", "Modify time", "Unsorted",
                           "Reverse order: toggle"};
    int r = dlg_list("Sort order", items, 6, p->sort);
    if (r < 0) return;
    if (r == 5) p->reverse = !p->reverse;
    else p->sort = r;
    char *cur = panel_current(p) ? xstrdup(panel_current(p)->name) : NULL;
    if (p->sort == SORT_NONE) panel_reload(p);
    else panel_sort(p);
    if (cur) panel_select_name(p, cur);
    free(cur);
}

static void filter_dialog(panel_t *p)
{
    char *f = dlg_input("Filter", "Show only files matching (shell pattern, empty = all):", p->filter ? p->filter : "");
    if (!f) return;
    free(p->filter);
    p->filter = *f ? f : NULL;
    if (!*f) free(f);
    panel_reload(p);
}

static void select_dialog(panel_t *p, int mark)
{
    char *g = dlg_input(mark ? "Select" : "Unselect", "Shell pattern (end with / for directories):", "*");
    if (!g) return;
    panel_mark_glob(p, g, mark);
    free(g);
}

static void dir_history(panel_t *p)
{
    if (!ndir_hist) return;
    const char **items = xmalloc((size_t)ndir_hist * sizeof *items);
    for (int i = 0; i < ndir_hist; i++) items[i] = dir_hist[ndir_hist - 1 - i];
    int r = dlg_list("Directory history", items, ndir_hist, 0);
    if (r >= 0) {
        char d[PATH_MAX];
        snprintf(d, sizeof d, "%s", items[r]);
        panel_chdir(p, d, NULL);
    }
    free(items);
}

static void cmd_history(void)
{
    if (!ncmd_hist) return;
    const char **items = xmalloc((size_t)ncmd_hist * sizeof *items);
    for (int i = 0; i < ncmd_hist; i++) items[i] = cmd_hist[ncmd_hist - 1 - i];
    int r = dlg_list("Command history", items, ncmd_hist, 0);
    if (r >= 0) le_set(&cmd, items[r]);
    free(items);
}

static void quick_cd(panel_t *p)
{
    char *d = dlg_input("Quick cd", "Directory:", "");
    if (!d) return;
    if (*d) panel_chdir(p, d, NULL);
    free(d);
}

static void about(void)
{
    dlg_info("About",
             "mmc %s - mini midnight commander\n\n"
             "A two-panel file manager in one static binary.\n"
             "No libraries, no terminfo, no runtime.\n\n"
             "Licensed under the GNU GPL v3.",
             MMC_VERSION);
}

static void do_find(void)
{
    char found[PATH_MAX];
    if (!find_run(ACTIVE->cwd, found, sizeof found)) return;
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s", found);
    path_parent(dir);
    panel_chdir(ACTIVE, dir, path_base(found));
}

static void do_action(int a, panel_t *target);

/* ---------------------------------------------------------------- pull-down menus */

typedef struct {
    const char *label;
    const char *keys;
    int action;
} mitem_t;

static const mitem_t menu_panel[] = {
    {"Full listing", "", A_VIEW_FULL},
    {"Brief listing", "", A_VIEW_BRIEF},
    {"Long listing", "", A_VIEW_LONG},
    {NULL, NULL, 0},
    {"Sort order...", "", A_SORT},
    {"Filter...", "", A_FILTER},
    {NULL, NULL, 0},
    {"Directory history", "M-h", A_DIRHIST},
    {"Quick cd", "M-c", A_QUICKCD},
    {"Reload", "C-r", A_RELOAD},
};

static const mitem_t menu_file[] = {
    {"View", "F3", A_VIEW},
    {"Edit", "F4", A_EDIT},
    {"New file", "S-F4", A_NEWFILE},
    {"Copy", "F5", A_COPY},
    {"Rename/Move", "F6", A_MOVE},
    {"Rename in place", "S-F6", A_RENAME},
    {"Make directory", "F7", A_MKDIR},
    {"Delete", "F8", A_DELETE},
    {NULL, NULL, 0},
    {"Chmod", "C-x c", A_CHMOD},
    {"Chown", "C-x o", A_CHOWN},
    {"Symlink", "C-x s", A_SYMLINK},
    {NULL, NULL, 0},
    {"Select group", "+", A_SELECT},
    {"Unselect group", "-", A_UNSELECT},
    {"Invert selection", "*", A_INVERT},
    {NULL, NULL, 0},
    {"Exit", "F10", A_QUIT},
};

static const mitem_t menu_command[] = {
    {"Find file", "M-?", A_FIND},
    {"Quick search", "C-s", A_QSEARCH},
    {"Compare directories", "C-x d", A_COMPARE},
    {"Directory size", "C-Space", A_DIRSIZE},
    {NULL, NULL, 0},
    {"Swap panels", "C-u", A_SWAP},
    {"Other panel: same dir", "M-i", A_SAMEDIR},
    {"Other panel: dir under cursor", "M-o", A_OTHERDIR},
    {NULL, NULL, 0},
    {"Command history", "M-p", A_CMDHIST},
    {"Shell", "C-o", A_SHELL},
};

static const mitem_t menu_options[] = {
    {"Show hidden files", "M-.", A_HIDDEN},
    {"Directories first", "", A_DIRSFIRST},
    {"Mouse support", "", A_MOUSE},
    {NULL, NULL, 0},
    {"Help", "F1", A_HELP},
    {"About", "", A_ABOUT},
};

static const mitem_t *menus[] = {menu_panel, menu_file, menu_command, menu_options, menu_panel};
static const int menu_len[] = {ARRAY_LEN(menu_panel), ARRAY_LEN(menu_file), ARRAY_LEN(menu_command),
                               ARRAY_LEN(menu_options), ARRAY_LEN(menu_panel)};

static int item_checked(int action)
{
    switch (action) {
    case A_HIDDEN: return g_show_hidden;
    case A_DIRSFIRST: return g_dirs_first;
    case A_MOUSE: return g_mouse_on;
    default: return -1;
    }
}

static int menu_width(int m)
{
    int w = 0;
    for (int i = 0; i < menu_len[m]; i++)
        if (menus[m][i].label) w = MAX(w, (int)strlen(menus[m][i].label) + (int)strlen(menus[m][i].keys) + 7);
    return w;
}

static void draw_menu(int m, int sel)
{
    draw_main();
    scr_fill(0, 0, COLS, ' ', C_MENUBAR);
    for (int i = 0; i < 5; i++) {
        int c = i == m ? C_MENU_SEL : C_MENUBAR;
        scr_printf(0, menu_x(i) - 1, COLS, c, " %s ", menu_names[i]);
    }
    int w = menu_width(m), h = menu_len[m] + 2;
    int x = MIN(menu_x(m) - 1, COLS - w - 1);
    if (x < 0) x = 0;
    for (int i = 0; i < h; i++) scr_fill(1 + i, x, w, ' ', C_MENU);
    scr_box(1, x, h, w, C_MENU, 0);
    for (int i = 0; i < menu_len[m]; i++) {
        const mitem_t *it = &menus[m][i];
        int y = 2 + i;
        if (!it->label) {
            scr_putc(y, x, C_MENU, box_ch(BX_V_HR));
            scr_hline(y, x + 1, w - 2, C_MENU, 0);
            scr_putc(y, x + w - 1, C_MENU, box_ch(BX_V_HL));
            continue;
        }
        int c = i == sel ? C_MENU_SEL : C_MENU;
        scr_fill(y, x + 1, w - 2, ' ', c);
        int chk = item_checked(it->action);
        if (m == 0 || m == 4) {
            panel_t *p = &panels[m == 0 ? 0 : 1];
            if ((it->action == A_VIEW_FULL && p->view == VIEW_FULL) ||
                (it->action == A_VIEW_BRIEF && p->view == VIEW_BRIEF) ||
                (it->action == A_VIEW_LONG && p->view == VIEW_LONG))
                chk = 1;
        }
        if (chk == 1) scr_putc(y, x + 1, c, g_utf8 ? 0x2713 : '*');
        scr_put(y, x + 3, w - 4, c, it->label);
        int kw = (int)strlen(it->keys);
        scr_put(y, x + w - 2 - kw, kw, c, it->keys);
    }
    scr_shadow(1, x, h, w);
    scr_cursor(-1, -1);
}

static void next_item(int m, int *sel, int dir)
{
    int n = menu_len[m];
    for (int k = 0; k < n; k++) {
        *sel = (*sel + dir + n) % n;
        if (menus[m][*sel].label) return;
    }
}

static void run_menu(int m)
{
    int sel = 0;
    for (;;) {
        draw_menu(m, sel);
        scr_flush();
        int k = key_read(-1);
        switch (k) {
        case KEY_RESIZE: break;
        case KEY_ESC: case KEY_F(9): case KEY_F(10): case CTRL('c'): return;
        case KEY_LEFT: m = (m + 4) % 5; sel = 0; break;
        case KEY_RIGHT: m = (m + 1) % 5; sel = 0; break;
        case KEY_UP: next_item(m, &sel, -1); break;
        case KEY_DOWN: next_item(m, &sel, 1); break;
        case KEY_HOME: sel = 0; break;
        case KEY_END: sel = menu_len[m] - 1; break;
        case KEY_ENTER:
            do_action(menus[m][sel].action, m == 0 ? &panels[0] : m == 4 ? &panels[1] : ACTIVE);
            return;
        case KEY_MOUSE: {
            if (!g_mouse.press || g_mouse.button != 0) break;
            if (g_mouse.y == 0) {
                for (int i = 4; i >= 0; i--)
                    if (g_mouse.x >= menu_x(i) - 1) { m = i; sel = 0; break; }
                break;
            }
            int w = menu_width(m);
            int x = MAX(0, MIN(menu_x(m) - 1, COLS - w - 1));
            int i = g_mouse.y - 2;
            if (g_mouse.x > x && g_mouse.x < x + w - 1 && i >= 0 && i < menu_len[m] && menus[m][i].label) {
                do_action(menus[m][i].action, m == 0 ? &panels[0] : m == 4 ? &panels[1] : ACTIVE);
                return;
            }
            return; /* click outside closes */
        }
        default:
            /* first letter jumps to and runs an item */
            if (k > 32 && k < 127) {
                for (int i = 0; i < menu_len[m]; i++)
                    if (menus[m][i].label && tolower((unsigned char)menus[m][i].label[0]) == tolower(k)) {
                        do_action(menus[m][i].action, m == 0 ? &panels[0] : m == 4 ? &panels[1] : ACTIVE);
                        return;
                    }
            }
            break;
        }
    }
}

static void user_menu(void)
{
    /* F2: every command in one searchable list */
    const mitem_t *all[64];
    const char *labels[64];
    char buf[64][64];
    int n = 0;
    for (int m = 1; m < 4; m++)
        for (int i = 0; i < menu_len[m] && n < 64; i++) {
            if (!menus[m][i].label) continue;
            all[n] = &menus[m][i];
            snprintf(buf[n], sizeof buf[n], "%-30s %s", menus[m][i].label, menus[m][i].keys);
            labels[n] = buf[n];
            n++;
        }
    int r = dlg_list("Commands (type to search)", labels, n, 0);
    if (r >= 0) do_action(all[r]->action, ACTIVE);
}

/* ---------------------------------------------------------------- actions */

static void swap_panels(void)
{
    panel_t t = panels[0];
    panels[0] = panels[1];
    panels[1] = t;
    active = !active;
}

static void do_action(int a, panel_t *p)
{
    panel_t *o = p == &panels[0] ? &panels[1] : &panels[0];
    switch (a) {
    case A_HELP: viewer_run_text("Help", g_help_text, strlen(g_help_text)); break;
    case A_USERMENU: user_menu(); break;
    case A_MENU: run_menu(active == 0 ? 0 : 4); break;
    case A_VIEW: view_current(p); break;
    case A_EDIT: edit_current(p); break;
    case A_NEWFILE: new_file(p); break;
    case A_COPY: op_copy(p, o, 0); break;
    case A_MOVE: op_copy(p, o, 1); break;
    case A_RENAME: op_rename_inplace(p); break;
    case A_MKDIR: op_mkdir(p); if (!strcmp(p->cwd, o->cwd)) panel_reload(o); break;
    case A_DELETE: op_delete(p); if (!strcmp(p->cwd, o->cwd)) panel_reload(o); break;
    case A_CHMOD: op_chmod(p); break;
    case A_CHOWN: op_chown(p); break;
    case A_SYMLINK: op_symlink(p, o); break;
    case A_SELECT: select_dialog(p, 1); break;
    case A_UNSELECT: select_dialog(p, 0); break;
    case A_INVERT: panel_invert_marks(p); break;
    case A_QUIT:
        if (dlg_confirm("Quit", "Do you really want to quit mmc?")) quit_flag = 1;
        break;
    case A_FIND: do_find(); break;
    case A_QSEARCH: qs_on = 1; qs[0] = 0; break;
    case A_SHELL:
        term_restore();
        printf("\nType 'exit' to return to mmc.\n");
        fflush(stdout);
        term_resume();
        run_command(p->cwd, NULL, 0);
        panel_reload(&panels[0]);
        panel_reload(&panels[1]);
        break;
    case A_COMPARE: compare_dirs(&panels[0], &panels[1]); break;
    case A_DIRSIZE: op_dirsize(p); break;
    case A_SWAP: swap_panels(); break;
    case A_RELOAD: panel_reload(p); break;
    case A_HIDDEN:
        g_show_hidden = !g_show_hidden;
        panel_reload(&panels[0]);
        panel_reload(&panels[1]);
        break;
    case A_DIRSFIRST:
        g_dirs_first = !g_dirs_first;
        panel_reload(&panels[0]);
        panel_reload(&panels[1]);
        break;
    case A_MOUSE:
        g_mouse_on = !g_mouse_on;
        term_restore();
        term_resume();
        break;
    case A_SORT: sort_dialog(p); break;
    case A_FILTER: filter_dialog(p); break;
    case A_VIEW_FULL: p->view = VIEW_FULL; break;
    case A_VIEW_BRIEF: p->view = VIEW_BRIEF; break;
    case A_VIEW_LONG: p->view = VIEW_LONG; break;
    case A_DIRHIST: dir_history(p); break;
    case A_CMDHIST: cmd_history(); break;
    case A_SAMEDIR: {
        char d[PATH_MAX];
        snprintf(d, sizeof d, "%s", p->cwd);
        panel_chdir(o, d, NULL);
        break;
    }
    case A_OTHERDIR: {
        fentry_t *e = panel_current(p);
        char d[PATH_MAX];
        if (e && e->is_dir) path_join(d, sizeof d, p->cwd, e->name);
        else snprintf(d, sizeof d, "%s", p->cwd);
        panel_chdir(o, d, NULL);
        break;
    }
    case A_QUICKCD: quick_cd(p); break;
    case A_ABOUT: about(); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- key handling */

static void quick_search_step(panel_t *p, int from_next)
{
    size_t l = strlen(qs);
    if (!l) return;
    for (int k = 0; k < p->n; k++) {
        int i = (p->cur + k + from_next) % p->n;
        if (str_icase_prefix(p->e[i].name, qs)) { panel_set_cur(p, i); return; }
    }
}

static int handle_quick_search(int k)
{
    panel_t *p = ACTIVE;
    size_t l = strlen(qs);
    if (k == KEY_BACKSPACE) {
        if (l) {
            qs[l - 1] = 0;
            /* drop a whole UTF-8 sequence */
            while (l > 1 && ((unsigned char)qs[l - 2] & 0xC0) == 0x80 && ((unsigned char)qs[l - 2] & 0xC0) != 0xC0) {
                qs[--l - 1] = 0;
            }
        } else qs_on = 0;
        return 1;
    }
    if (k == CTRL('s') || k == KEY_ALT('s')) { quick_search_step(p, 1); return 1; }
    if (k >= 32 && k < KEY_SPECIAL && k != 127) {
        char u[5];
        int n = utf8_encode((uint32_t)k, u);
        if (l + (size_t)n < sizeof qs) {
            memcpy(qs + l, u, (size_t)n);
            qs[l + (size_t)n] = 0;
            /* stay on the current entry when it still matches */
            if (!str_icase_prefix(p->e[p->cur].name, qs)) quick_search_step(p, 0);
            if (!str_icase_prefix(p->e[p->cur].name, qs)) qs[l] = 0; /* no match: refuse the char */
        }
        return 1;
    }
    qs_on = 0;
    if (k == KEY_ESC || k == KEY_ENTER) {
        if (k == KEY_ENTER) enter_entry(p);
        return 1;
    }
    return 0; /* let the key do its normal job */
}

static void handle_mouse(void)
{
    mouse_ev_t m = g_mouse;
    if (m.y == ROWS - 1 && m.press && m.button == 0) {
        int f = keybar_hit(m.x);
        static const int fk[] = {0, A_HELP, A_USERMENU, A_VIEW, A_EDIT, A_COPY, A_MOVE, A_MKDIR, A_DELETE, A_MENU, A_QUIT};
        if (f) do_action(fk[f], ACTIVE);
        return;
    }
    if (m.y == 0 && m.press && m.button == 0) {
        for (int i = 4; i >= 0; i--)
            if (m.x >= menu_x(i) - 1) { run_menu(i); return; }
        run_menu(0);
        return;
    }
    for (int k = 0; k < 2; k++) {
        int i = k == 0 ? active : !active; /* the active panel wins where they overlap */
        panel_t *p = &panels[i];
        if (m.x < p->x || m.x >= p->x + p->w || m.y < p->y || m.y >= p->y + p->h) continue;
        if (m.button == 64) { panel_move(p, -3); return; }
        if (m.button == 65) { panel_move(p, 3); return; }
        if (!m.press) return;
        active = i;
        qs_on = 0;
        int idx = panel_hit(p, m.y, m.x);
        if (idx < 0) return;
        if (m.button == 2) { panel_toggle_mark(p, idx); panel_set_cur(p, idx); return; }
        if (m.button != 0) return;
        panel_set_cur(p, idx);
        if (m.dbl) enter_entry(p);
        return;
    }
}

static void handle_ctrl_x(void)
{
    int k = key_read(2000);
    switch (k) {
    case 'd': case CTRL('d'): do_action(A_COMPARE, ACTIVE); break;
    case 'c': case CTRL('c'): do_action(A_CHMOD, ACTIVE); break;
    case 'o': case CTRL('o'): do_action(A_CHOWN, ACTIVE); break;
    case 's': case CTRL('s'): do_action(A_SYMLINK, ACTIVE); break;
    case 'p': insert_name_into_cmdline(1); break;
    case 't': {
        panel_t *p = ACTIVE;
        if (!p->nmarked) { insert_name_into_cmdline(0); break; }
        int save = p->cur;
        for (int i = 0; i < p->n; i++)
            if (p->e[i].marked) { p->cur = i; insert_name_into_cmdline(0); }
        p->cur = save;
        break;
    }
    default: break;
    }
}

static void handle_key(int k)
{
    panel_t *p = ACTIVE;
    int empty = cmd.len == 0;
    int page = panel_rows(p) * (p->view == VIEW_BRIEF ? 2 : 1) - 1;

    if (qs_on && handle_quick_search(k)) return;

    /* Alt-digit (Esc digit) works as F-key on terminals without function keys */
    if (k >= KEY_ALT('0') && k <= KEY_ALT('9')) k = KEY_F(k == KEY_ALT('0') ? 10 : (k & 0xff) - '0');

    switch (k) {
    case KEY_RESIZE: case KEY_NONE: return;
    case KEY_MOUSE: handle_mouse(); return;
    case KEY_TAB: active = !active; return;
    case KEY_UP: case CTRL('p'): panel_move(p, -1); return;
    case KEY_DOWN: case CTRL('n'): panel_move(p, 1); return;
    case KEY_PGUP: panel_move(p, -MAX(1, page)); return;
    case KEY_PGDN: panel_move(p, MAX(1, page)); return;
    case KEY_CTRL_PGUP: go_parent(p); return;
    case KEY_CTRL_PGDN: { fentry_t *e = panel_current(p); if (e && e->is_dir) enter_entry(p); return; }
    case KEY_HOME: case KEY_ALT('<'):
        if (!empty && k == KEY_HOME) break;
        panel_set_cur(p, 0);
        return;
    case KEY_END: case KEY_ALT('>'):
        if (!empty && k == KEY_END) break;
        panel_set_cur(p, p->n - 1);
        return;
    case KEY_LEFT:
        if (!empty) break;
        if (p->view == VIEW_BRIEF) panel_move(p, -panel_rows(p));
        else go_parent(p);
        return;
    case KEY_RIGHT:
        if (!empty) break;
        if (p->view == VIEW_BRIEF) panel_move(p, panel_rows(p));
        else { fentry_t *e = panel_current(p); if (e && e->is_dir) enter_entry(p); }
        return;
    case KEY_ENTER:
        if (!empty) execute_cmdline();
        else enter_entry(p);
        return;
    case KEY_ALT(KEY_ENTER): insert_name_into_cmdline(0); return;
    case KEY_BACKSPACE:
        if (empty) { go_parent(p); return; }
        break;
    case KEY_INS: case CTRL('t'):
        panel_toggle_mark(p, p->cur);
        panel_move(p, 1);
        return;
    case KEY_F(1): do_action(A_HELP, p); return;
    case KEY_F(2): do_action(A_USERMENU, p); return;
    case KEY_F(3): do_action(A_VIEW, p); return;
    case KEY_F(4): do_action(A_EDIT, p); return;
    case KEY_F(5): do_action(A_COPY, p); return;
    case KEY_F(6): do_action(A_MOVE, p); return;
    case KEY_F(7): do_action(A_MKDIR, p); return;
    case KEY_F(8): case KEY_DEL:
        if (k == KEY_DEL && !empty) break;
        do_action(A_DELETE, p);
        return;
    case KEY_F(9): do_action(A_MENU, p); return;
    case KEY_F(10): do_action(A_QUIT, p); return;
    case KEY_F(14): do_action(A_NEWFILE, p); return;
    case KEY_F(15): do_action(A_COPY, p); return;
    case KEY_F(16): do_action(A_RENAME, p); return;
    case CTRL('o'): do_action(A_SHELL, p); return;
    case CTRL('r'): do_action(A_RELOAD, p); return;
    case CTRL('u'): if (empty) { do_action(A_SWAP, p); return; } break;
    case CTRL('l'): scr_invalidate(); return;
    case CTRL('s'): case KEY_ALT('s'): do_action(A_QSEARCH, p); return;
    case 0: do_action(A_DIRSIZE, p); return; /* Ctrl-Space */
    case CTRL('x'): handle_ctrl_x(); return;
    case KEY_ALT('.'): do_action(A_HIDDEN, p); return;
    case KEY_ALT('?'): do_action(A_FIND, p); return;
    case KEY_ALT('h'): do_action(A_DIRHIST, p); return;
    case KEY_ALT('c'): do_action(A_QUICKCD, p); return;
    case KEY_ALT('i'): do_action(A_SAMEDIR, p); return;
    case KEY_ALT('o'): do_action(A_OTHERDIR, p); return;
    case KEY_ALT('t'): p->view = (p->view + 1) % VIEW_COUNT; return;
    case KEY_ALT('p'):
        if (ncmd_hist && cmd_hist_pos > 0) le_set(&cmd, cmd_hist[--cmd_hist_pos]);
        return;
    case KEY_ALT('n'):
        if (cmd_hist_pos < ncmd_hist - 1) le_set(&cmd, cmd_hist[++cmd_hist_pos]);
        else { cmd_hist_pos = ncmd_hist; le_set(&cmd, ""); }
        return;
    case KEY_ALT('H'): do_action(A_CMDHIST, p); return;
    case KEY_ESC: case CTRL('c'): case CTRL('g'):
        le_set(&cmd, "");
        return;
    case '+': if (empty) { do_action(A_SELECT, p); return; } break;
    case '-': if (empty) { do_action(A_UNSELECT, p); return; } break;
    case '*': if (empty) { do_action(A_INVERT, p); return; } break;
    default: break;
    }
    le_key(&cmd, k);
}

/* ---------------------------------------------------------------- startup */

static void usage(FILE *f)
{
    fprintf(f,
            "mmc %s - mini midnight commander, a static two-panel file manager\n\n"
            "usage: mmc [options] [left_dir [right_dir]]\n\n"
            "  -a            ASCII line drawing (no Unicode box characters)\n"
            "  -b            black and white\n"
            "  -d            no mouse\n"
            "  -u            force UTF-8 output (default: from LANG/LC_ALL/LC_CTYPE)\n"
            "  -P file       write the last active directory to file on exit\n"
            "  -V            print the version\n"
            "  -h            this help\n\n"
            "Environment: MMC_EDITOR=cmd uses an external editor for F4.\n"
            "Inside mmc press F1 for the key reference.\n",
            MMC_VERSION);
}

static int locale_is_utf8(void)
{
    const char *vars[] = {"LC_ALL", "LC_CTYPE", "LANG"};
    for (int i = 0; i < 3; i++) {
        const char *v = getenv(vars[i]);
        if (v && *v) return strcasestr(v, "utf-8") || strcasestr(v, "utf8");
    }
    return 0;
}

int main(int argc, char **argv)
{
    int force_ascii = 0, force_utf8 = 0;
    const char *dirs[2] = {NULL, NULL};
    int nd = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] == '-' && a[1] && nd == 0) {
            if (!strcmp(a, "--help")) { usage(stdout); return 0; }
            if (!strcmp(a, "--version")) { printf("mmc %s\n", MMC_VERSION); return 0; }
            for (const char *f = a + 1; *f; f++) {
                switch (*f) {
                case 'a': force_ascii = 1; break;
                case 'b': g_mono = 1; break;
                case 'd': g_mouse_on = 0; break;
                case 'u': force_utf8 = 1; break;
                case 'V': printf("mmc %s\n", MMC_VERSION); return 0;
                case 'h': usage(stdout); return 0;
                case 'P':
                    if (f[1]) { last_dir_file = (char *)f + 1; }
                    else if (i + 1 < argc) { last_dir_file = argv[++i]; }
                    else { usage(stderr); return 2; }
                    goto next_arg; /* the rest of this argument was the file name */
                default:
                    fprintf(stderr, "mmc: unknown option -%c\n", *f);
                    usage(stderr);
                    return 2;
                }
            }
        next_arg:
            continue;
        }
        if (nd < 2) dirs[nd++] = a;
    }
    g_utf8 = force_utf8 || (!force_ascii && locale_is_utf8());
    if (force_ascii) g_utf8 = 0;
    if (getenv("NO_COLOR") && *getenv("NO_COLOR")) g_mono = 1;

    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd)) {
        const char *pwd = getenv("PWD");
        snprintf(cwd, sizeof cwd, "%s", pwd && pwd[0] == '/' ? pwd : "/");
    }
    for (int i = 0; i < 2; i++) {
        char d[PATH_MAX];
        const char *want = dirs[i] ? dirs[i] : (i == 1 && dirs[0] ? dirs[0] : cwd);
        if (path_normalize(d, sizeof d, cwd, want) != 0) snprintf(d, sizeof d, "%s", cwd);
        panels[i].view = VIEW_FULL;
        panels[i].sort = SORT_NAME;
        if (panel_load(&panels[i], d, NULL) != 0) {
            fprintf(stderr, "mmc: cannot open %s: %s\n", d, panels[i].err);
            if (panel_load(&panels[i], cwd, NULL) != 0 && panel_load(&panels[i], "/", NULL) != 0) return 1;
        }
        hist_add(dir_hist, &ndir_hist, panels[i].cwd);
    }

    if (term_init() != 0) {
        fprintf(stderr, "mmc: standard input and output must be a terminal\n");
        return 1;
    }
    le_init(&cmd, "");
    g_redraw_bg = draw_main;

    while (!quit_flag) {
        g_redraw_bg = draw_main;
        if (!key_pending()) {
            draw_main();
            scr_flush();
        }
        int k = key_read(-1);
        if (k == KEY_RESIZE) continue;
        handle_key(k);
    }

    term_restore();
    if (last_dir_file) {
        FILE *f = fopen(last_dir_file, "w");
        if (f) {
            fprintf(f, "%s\n", ACTIVE->cwd);
            fclose(f);
        }
    }
    return 0;
}
