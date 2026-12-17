/* util.c - allocation, strings, UTF-8, paths and formatting helpers */
#include "mmc.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void die_oom(void)
{
    static const char msg[] = "mmc: out of memory\n";
    term_restore();
    if (write(2, msg, sizeof msg - 1) < 0) { /* nothing else to do */ }
    _exit(2);
}

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) die_oom();
    return p;
}

void *xcalloc(size_t n, size_t sz)
{
    void *p = calloc(n ? n : 1, sz ? sz : 1);
    if (!p) die_oom();
    return p;
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) die_oom();
    return q;
}

char *xstrdup(const char *s)
{
    return xstrndup(s, strlen(s));
}

char *xstrndup(const char *s, size_t n)
{
    char *p = xmalloc(n + 1);
    if (n) memcpy(p, s, n);
    p[n] = 0;
    return p;
}

char *xasprintf(const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    char *p = xmalloc((size_t)n + 1);
    vsnprintf(p, (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    return p;
}

/* ---------------------------------------------------------------- strbuf */

static void sb_grow(strbuf_t *b, size_t extra)
{
    if (b->len + extra + 1 <= b->cap) return;
    size_t nc = b->cap ? b->cap : 64;
    while (nc < b->len + extra + 1) nc *= 2;
    b->s = xrealloc(b->s, nc);
    b->cap = nc;
}

void sb_add(strbuf_t *b, const char *s, size_t n)
{
    sb_grow(b, n);
    if (n) memcpy(b->s + b->len, s, n);
    b->len += n;
    b->s[b->len] = 0;
}

void sb_adds(strbuf_t *b, const char *s) { sb_add(b, s, strlen(s)); }

void sb_addc(strbuf_t *b, char c) { sb_add(b, &c, 1); }

void sb_printf(strbuf_t *b, const char *fmt, ...)
{
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0) {
        sb_grow(b, (size_t)n);
        vsnprintf(b->s + b->len, (size_t)n + 1, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

void sb_free(strbuf_t *b)
{
    free(b->s);
    b->s = NULL;
    b->len = b->cap = 0;
}

/* ---------------------------------------------------------------- UTF-8 */

int utf8_decode(const char *str, size_t n, uint32_t *cp)
{
    const unsigned char *s = (const unsigned char *)str;
    if (n == 0) { *cp = 0; return 0; }
    unsigned c = s[0];
    if (c < 0x80) { *cp = c; return 1; }
    int len;
    uint32_t v, min;
    if ((c & 0xE0) == 0xC0) { len = 2; v = c & 0x1F; min = 0x80; }
    else if ((c & 0xF0) == 0xE0) { len = 3; v = c & 0x0F; min = 0x800; }
    else if ((c & 0xF8) == 0xF0) { len = 4; v = c & 0x07; min = 0x10000; }
    else { *cp = 0xFFFD; return 1; }
    if ((size_t)len > n) { *cp = 0xFFFD; return 1; }
    for (int i = 1; i < len; i++) {
        if ((s[i] & 0xC0) != 0x80) { *cp = 0xFFFD; return 1; }
        v = (v << 6) | (s[i] & 0x3F);
    }
    if (v < min || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) { *cp = 0xFFFD; return 1; }
    *cp = v;
    return len;
}

int utf8_encode(uint32_t cp, char *out)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

struct range { uint32_t lo, hi; };

/* zero-width: combining marks and format characters (main blocks only) */
static const struct range zero_w[] = {
    {0x0300, 0x036F}, {0x0483, 0x0489}, {0x0591, 0x05BD}, {0x05BF, 0x05BF}, {0x05C1, 0x05C2},
    {0x05C4, 0x05C5}, {0x05C7, 0x05C7}, {0x0610, 0x061A}, {0x064B, 0x065F}, {0x0670, 0x0670},
    {0x06D6, 0x06DC}, {0x06DF, 0x06E4}, {0x06E7, 0x06E8}, {0x06EA, 0x06ED}, {0x0900, 0x0902},
    {0x093A, 0x093A}, {0x093C, 0x093C}, {0x0941, 0x0948}, {0x094D, 0x094D}, {0x0951, 0x0957},
    {0x0E31, 0x0E31}, {0x0E34, 0x0E3A}, {0x0E47, 0x0E4E}, {0x1AB0, 0x1AFF}, {0x1DC0, 0x1DFF},
    {0x200B, 0x200F}, {0x202A, 0x202E}, {0x2060, 0x2064}, {0x20D0, 0x20FF}, {0xFE00, 0xFE0F},
    {0xFE20, 0xFE2F}, {0xFEFF, 0xFEFF}, {0xE0100, 0xE01EF},
};

/* double-width: East Asian Wide/Fullwidth and emoji blocks */
static const struct range wide_w[] = {
    {0x1100, 0x115F}, {0x231A, 0x231B}, {0x2329, 0x232A}, {0x23E9, 0x23EC}, {0x23F0, 0x23F0},
    {0x23F3, 0x23F3}, {0x25FD, 0x25FE}, {0x2614, 0x2615}, {0x2648, 0x2653}, {0x267F, 0x267F},
    {0x2693, 0x2693}, {0x26A1, 0x26A1}, {0x26AA, 0x26AB}, {0x26BD, 0x26BE}, {0x26C4, 0x26C5},
    {0x26CE, 0x26CE}, {0x26D4, 0x26D4}, {0x26EA, 0x26EA}, {0x26F2, 0x26F3}, {0x26F5, 0x26F5},
    {0x26FA, 0x26FA}, {0x26FD, 0x26FD}, {0x2705, 0x2705}, {0x270A, 0x270B}, {0x2728, 0x2728},
    {0x274C, 0x274C}, {0x274E, 0x274E}, {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797},
    {0x27B0, 0x27B0}, {0x27BF, 0x27BF}, {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55},
    {0x2E80, 0x303E}, {0x3041, 0x33FF}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xA000, 0xA4CF},
    {0xA960, 0xA97F}, {0xAC00, 0xD7A3}, {0xF900, 0xFAFF}, {0xFE10, 0xFE19}, {0xFE30, 0xFE6F},
    {0xFF00, 0xFF60}, {0xFFE0, 0xFFE6}, {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF}, {0x1F18E, 0x1F18E},
    {0x1F191, 0x1F19A}, {0x1F200, 0x1F251}, {0x1F300, 0x1F64F}, {0x1F680, 0x1F6FF},
    {0x1F7E0, 0x1F7EB}, {0x1F90C, 0x1F9FF}, {0x1FA70, 0x1FAFF}, {0x20000, 0x2FFFD},
    {0x30000, 0x3FFFD},
};

static int in_ranges(uint32_t cp, const struct range *r, size_t n)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (cp < r[mid].lo) hi = mid;
        else if (cp > r[mid].hi) lo = mid + 1;
        else return 1;
    }
    return 0;
}

int cp_width(uint32_t cp)
{
    if (cp < 0x300) return 1;
    if (in_ranges(cp, zero_w, ARRAY_LEN(zero_w))) return 0;
    if (in_ranges(cp, wide_w, ARRAY_LEN(wide_w))) return 2;
    return 1;
}

int str_width(const char *s)
{
    int w = 0;
    size_t n = strlen(s);
    while (n) {
        uint32_t cp;
        int k = utf8_decode(s, n, &cp);
        if (!g_utf8 && cp >= 0x80) { cp = '?'; k = 1; }
        w += (cp < 32 || cp == 127) ? 1 : cp_width(cp);
        s += k;
        n -= (size_t)k;
    }
    return w;
}

size_t utf8_prev(const char *s, size_t pos)
{
    if (pos == 0) return 0;
    size_t p = pos - 1;
    int steps = 0;
    while (p > 0 && ((unsigned char)s[p] & 0xC0) == 0x80 && steps < 3) { p--; steps++; }
    /* validate: the sequence starting at p must end exactly at pos */
    uint32_t cp;
    if ((size_t)utf8_decode(s + p, pos - p, &cp) != pos - p) return pos - 1;
    return p;
}

size_t utf8_next(const char *s, size_t len, size_t pos)
{
    if (pos >= len) return len;
    uint32_t cp;
    return pos + (size_t)utf8_decode(s + pos, len - pos, &cp);
}

/* ---------------------------------------------------------------- paths */

void path_join(char *out, size_t outsz, const char *dir, const char *name)
{
    if (name[0] == '/') snprintf(out, outsz, "%s", name);
    else if (dir[0] && dir[strlen(dir) - 1] == '/') snprintf(out, outsz, "%s%s", dir, name);
    else snprintf(out, outsz, "%s/%s", dir, name);
}

const char *path_base(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

void path_parent(char *p)
{
    char *s = strrchr(p, '/');
    if (!s) return;
    if (s == p) p[1] = 0;
    else *s = 0;
}

int path_normalize(char *out, size_t outsz, const char *base, const char *p)
{
    char tmp[PATH_MAX * 2];
    if (p[0] == '~' && (p[1] == 0 || p[1] == '/')) snprintf(tmp, sizeof tmp, "%s%s", home_dir(), p + 1);
    else if (p[0] == '/') snprintf(tmp, sizeof tmp, "%s", p);
    else snprintf(tmp, sizeof tmp, "%s/%s", base, p);

    /* split on '/' and rebuild, resolving . and .. lexically */
    char res[PATH_MAX * 2];
    size_t rl = 0;
    res[0] = 0;
    char *save = NULL;
    for (char *tok = strtok_r(tmp, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        if (!strcmp(tok, ".")) continue;
        if (!strcmp(tok, "..")) {
            while (rl > 0 && res[rl - 1] != '/') rl--;
            if (rl > 0) rl--;
            res[rl] = 0;
            continue;
        }
        size_t tl = strlen(tok);
        if (rl + 1 + tl + 1 > sizeof res) return -1;
        res[rl++] = '/';
        memcpy(res + rl, tok, tl);
        rl += tl;
        res[rl] = 0;
    }
    if (rl == 0) { res[0] = '/'; res[1] = 0; rl = 1; }
    if (rl + 1 > outsz) return -1;
    memcpy(out, res, rl + 1);
    return 0;
}

int path_is_inside(const char *dir, const char *sub)
{
    size_t n = strlen(dir);
    if (n == 1 && dir[0] == '/') return 1;
    return strncmp(dir, sub, n) == 0 && (sub[n] == 0 || sub[n] == '/');
}

void path_tilde(char *out, size_t outsz, const char *p)
{
    const char *h = home_dir();
    size_t n = strlen(h);
    if (n > 1 && strncmp(h, p, n) == 0 && (p[n] == 0 || p[n] == '/'))
        snprintf(out, outsz, "~%s", p + n);
    else
        snprintf(out, outsz, "%s", p);
}

const char *home_dir(void)
{
    const char *h = getenv("HOME");
    return (h && *h) ? h : "/";
}

char *shell_quote(const char *s)
{
    strbuf_t b = {0};
    sb_addc(&b, '\'');
    for (; *s; s++) {
        if (*s == '\'') sb_adds(&b, "'\\''");
        else sb_addc(&b, *s);
    }
    sb_addc(&b, '\'');
    return b.s;
}

int write_all(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------------------------------------------------------------- formatting */

void fmt_size(char *out, size_t outsz, unsigned long long n, int width)
{
    static const char units[] = "KMGTPE";
    snprintf(out, outsz, "%llu", n);
    if ((int)strlen(out) <= width) return;
    double v = (double)n;
    for (int u = 0; units[u]; u++) {
        v /= 1024.0;
        if (v < 10 && width >= 4) snprintf(out, outsz, "%.1f%c", v, units[u]);
        else snprintf(out, outsz, "%.0f%c", v, units[u]);
        if ((int)strlen(out) <= width) return;
    }
}

void fmt_size_human(char *out, size_t outsz, unsigned long long n)
{
    static const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    double v = (double)n;
    int u = 0;
    while (v >= 1024 && u < 6) { v /= 1024; u++; }
    if (u == 0) snprintf(out, outsz, "%llu B", n);
    else snprintf(out, outsz, "%.1f %s", v, units[u]);
}

void fmt_time(char *out, size_t outsz, time_t t)
{
    static const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    struct tm tm;
    if (!localtime_r(&t, &tm)) { snprintf(out, outsz, "?"); return; }
    time_t now = time(NULL);
    /* recent (within ~6 months) -> time of day, else year, as ls does */
    if (t > now - 15778476 && t < now + 3600)
        snprintf(out, outsz, "%s %2d %02d:%02d", mon[tm.tm_mon], tm.tm_mday, tm.tm_hour, tm.tm_min);
    else
        snprintf(out, outsz, "%s %2d  %4d", mon[tm.tm_mon], tm.tm_mday, tm.tm_year + 1900);
}

void fmt_mode(char *o, mode_t m)
{
    o[0] = S_ISDIR(m) ? 'd' : S_ISLNK(m) ? 'l' : S_ISCHR(m) ? 'c' : S_ISBLK(m) ? 'b'
         : S_ISFIFO(m) ? 'p' : S_ISSOCK(m) ? 's' : '-';
    o[1] = (m & S_IRUSR) ? 'r' : '-';
    o[2] = (m & S_IWUSR) ? 'w' : '-';
    o[3] = (m & S_ISUID) ? ((m & S_IXUSR) ? 's' : 'S') : ((m & S_IXUSR) ? 'x' : '-');
    o[4] = (m & S_IRGRP) ? 'r' : '-';
    o[5] = (m & S_IWGRP) ? 'w' : '-';
    o[6] = (m & S_ISGID) ? ((m & S_IXGRP) ? 's' : 'S') : ((m & S_IXGRP) ? 'x' : '-');
    o[7] = (m & S_IROTH) ? 'r' : '-';
    o[8] = (m & S_IWOTH) ? 'w' : '-';
    o[9] = (m & S_ISVTX) ? ((m & S_IXOTH) ? 't' : 'T') : ((m & S_IXOTH) ? 'x' : '-');
    o[10] = 0;
}

/* /etc/passwd and /etc/group are parsed directly: static glibc cannot load NSS modules,
 * and this keeps the binary identical in behaviour under musl and glibc. */
struct idname { unsigned id; char *name; };
struct idcache { struct idname *v; int n; int loaded; };
static struct idcache users, groups;

static void load_ids(struct idcache *c, const char *file)
{
    c->loaded = 1;
    FILE *f = fopen(file, "re");
    if (!f) return;
    char line[1024];
    int cap = 0;
    while (fgets(line, sizeof line, f)) {
        char *name = line, *p = strchr(line, ':');
        if (!p) continue;
        *p++ = 0;
        p = strchr(p, ':'); /* skip password */
        if (!p) continue;
        p++;
        char *end;
        errno = 0;
        unsigned long id = strtoul(p, &end, 10);
        if (errno || end == p || *end != ':') continue;
        if (c->n == cap) {
            cap = cap ? cap * 2 : 64;
            c->v = xrealloc(c->v, (size_t)cap * sizeof *c->v);
        }
        c->v[c->n].id = (unsigned)id;
        c->v[c->n].name = xstrdup(name);
        c->n++;
    }
    fclose(f);
}

static const char *lookup_id(struct idcache *c, const char *file, unsigned id, char *buf, size_t bufsz)
{
    if (!c->loaded) load_ids(c, file);
    for (int i = 0; i < c->n; i++)
        if (c->v[i].id == id) return c->v[i].name;
    snprintf(buf, bufsz, "%u", id);
    return buf;
}

const char *user_name(uid_t uid)
{
    static char buf[16];
    return lookup_id(&users, "/etc/passwd", (unsigned)uid, buf, sizeof buf);
}

const char *group_name(gid_t gid)
{
    static char buf[16];
    return lookup_id(&groups, "/etc/group", (unsigned)gid, buf, sizeof buf);
}

int str_icase_prefix(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
    return 1;
}

const char *mem_icase_find(const char *hay, size_t hn, const char *needle, size_t nn)
{
    if (nn == 0) return hay;
    if (nn > hn) return NULL;
    int first = tolower((unsigned char)needle[0]);
    for (size_t i = 0; i + nn <= hn; i++) {
        if (tolower((unsigned char)hay[i]) != first) continue;
        size_t j = 1;
        while (j < nn && tolower((unsigned char)hay[i + j]) == tolower((unsigned char)needle[j])) j++;
        if (j == nn) return hay + i;
    }
    return NULL;
}
