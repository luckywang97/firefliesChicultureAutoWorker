#include "app.h"
#include "terminal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ============================ ANSI helpers ============================ */

#define C_RESET   "\x1b[0m"
#define C_BOLD    "\x1b[1m"
#define C_DIM     "\x1b[2m"
#define C_REV     "\x1b[7m"
#define C_UNDER   "\x1b[4m"
#define C_RED     "\x1b[31m"
#define C_GREEN   "\x1b[32m"
#define C_YELLOW  "\x1b[33m"
#define C_CYAN    "\x1b[36m"
#define C_GRAY    "\x1b[90m"

/* status_type values */
enum { ST_INFO = 1u << 0, ST_ERROR = 1u << 1, ST_SUCCESS = 1u << 2, ST_LOADING = 1u << 3 };

/* run_tasks per-date state */
enum { RUN_RUNNING = 1u << 0, RUN_OK = 1u << 1, RUN_FAIL = 1u << 2 };

/* focusable regions, in tab order */
enum {
    FOCUS_STUDENT   = 1u << 0,
    FOCUS_ADMIN     = 1u << 1,
    FOCUS_EXTRA     = 1u << 2,
    FOCUS_ADMIN_ANS = 1u << 3,
    FOCUS_CALENDAR  = 1u << 4,
    FOCUS_FIRST     = FOCUS_STUDENT,
    FOCUS_LAST      = FOCUS_CALENDAR
};

/* ============================ dynamic string ========================== */

typedef struct { char *p; size_t len, cap; } sb_t;

static void sb_ensure(sb_t *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return;
    size_t cap = sb->cap ? sb->cap : 1024;
    while (cap < sb->len + extra + 1) cap *= 2;
    sb->p = realloc(sb->p, cap);
    sb->cap = cap;
}
static void sb_add(sb_t *sb, const char *s) {
    size_t n = strlen(s);
    sb_ensure(sb, n);
    memcpy(sb->p + sb->len, s, n);
    sb->len += n;
    sb->p[sb->len] = '\0';
}
static void sb_addn(sb_t *sb, const char *s, size_t n) {
    sb_ensure(sb, n);
    memcpy(sb->p + sb->len, s, n);
    sb->len += n;
    sb->p[sb->len] = '\0';
}
static void sb_addf(sb_t *sb, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    sb_add(sb, buf);
}

/* ---- width-aware text (ANSI escapes have zero width; CJK is double-width) -- */

static int cp_width(unsigned cp) {
    if (cp == 0) return 0;
    if ((cp >= 0x1100 && cp <= 0x115F) ||                 /* Hangul Jamo      */
        (cp >= 0x2E80 && cp <= 0xA4CF && cp != 0x303F) || /* CJK/Kana/...     */
        (cp >= 0xAC00 && cp <= 0xD7A3) ||                 /* Hangul syllables */
        (cp >= 0xF900 && cp <= 0xFAFF) ||                 /* CJK compat       */
        (cp >= 0xFE30 && cp <= 0xFE4F) ||                 /* CJK compat forms */
        (cp >= 0xFF00 && cp <= 0xFF60) ||                 /* fullwidth forms  */
        (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x20000 && cp <= 0x3FFFD))                 /* CJK ext B+       */
        return 2;
    return 1;
}

/* Decode one UTF-8 char at p; store codepoint + byte length. */
static int utf8_next(const unsigned char *p, unsigned *cp, int *len) {
    if (*p < 0x80) { *cp = *p; *len = 1; return 1; }
    int n;
    if      ((*p & 0xE0) == 0xC0) { *cp = *p & 0x1F; n = 1; }
    else if ((*p & 0xF0) == 0xE0) { *cp = *p & 0x0F; n = 2; }
    else if ((*p & 0xF8) == 0xF0) { *cp = *p & 0x07; n = 3; }
    else { *cp = *p; *len = 1; return 1; }   /* invalid lead: treat as 1 byte */
    for (int i = 1; i <= n; i++) {
        if ((p[i] & 0xC0) != 0x80) { *cp = p[0]; *len = 1; return 1; }
        *cp = (*cp << 6) | (p[i] & 0x3F);
    }
    *len = n + 1;
    return 1;
}

/* Length of one SGR escape sequence at p (starting with ESC), else 0. */
static int esc_len(const unsigned char *p) {
    if (p[0] != 0x1b) return 0;
    const unsigned char *q = p + 1;
    if (*q == '[') { q++; while (*q && !(*q >= '@' && *q <= '~')) q++; if (*q) q++; }
    else if (*q) q++;
    return (int)(q - p);
}

/* Append src to sb, but stop at `maxcols` visible columns (escapes pass
 * through with zero width). Returns columns actually emitted. */
static int sb_add_clip(sb_t *sb, const char *src, int maxcols) {
    int w = 0;
    const unsigned char *p = (const unsigned char *)src;
    while (*p) {
        int e = esc_len(p);
        if (e) { sb_addn(sb, (const char *)p, (size_t)e); p += e; continue; }
        unsigned cp; int len;
        utf8_next(p, &cp, &len);
        int cw = cp_width(cp);
        if (w + cw > maxcols) break;
        sb_addn(sb, (const char *)p, (size_t)len);
        w += cw;
        p += len;
    }
    return w;
}

/* ============================ app state =============================== */

/* modal_t.flags */
#define M_ACTIVE (1u << 0)   /* modal open? */
#define M_ADMIN  (1u << 1)   /* which account this modal edits */
#define M_PASS   (1u << 2)   /* focused field: set = password, clear = email */

typedef struct {
    unsigned flags;
    char email[256];
    char pass[256];
    char msg[256];
} modal_t;

/* app_t.flags */
#define F_USER_VALID  (1u << 0)
#define F_ADMIN_VALID (1u << 1)
#define F_EXTRA_READ  (1u << 2)   /* OPT_EXTRA_READ, default on */
#define F_ADMIN_ANS   (1u << 3)   /* OPT_PERFECT, needs admin session */
#define F_FORCE_CLEAR (1u << 4)   /* wipe the whole screen on the next render (after resize) */
#define F_QUIT        (1u << 5)

typedef struct {
    session_t user, admin;
    char user_name[256];
    char admin_name[256];
    unsigned flags;

    /* calendar */
    int  view_year, view_month;   /* month shown; month is 0..11 */
    int  cur_year, cur_month, cur_day;
    int  today_year, today_month, today_day;

    /* selected dates as packed YYYYMMDD ints, kept sorted */
    int *sel;
    int  sel_count, sel_cap;

    unsigned focus;
    char status[512];
    unsigned status_type;

    modal_t modal;
} app_t;

/* ============================ small utils ============================ */

static void set_status(app_t *s, unsigned type, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s->status, sizeof(s->status), fmt, ap);
    va_end(ap);
    s->status_type = type;
}

static int days_in_month(int y, int m) {           /* m is 0..11 */
    static const int d[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m];
}

static int weekday_of(int y, int m, int d) {       /* 0 Sun .. 6 Sat */
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = y - 1900;
    t.tm_mon  = m;
    t.tm_mday = d;
    t.tm_hour = 12;
    mktime(&t);
    return t.tm_wday;
}

static int to_ymd(int y, int m, int d) {           /* m 0..11 -> YYYYMMDD */
    return y * 10000 + (m + 1) * 100 + d;
}

static int is_weekend(int y, int m, int d) {
    int wd = weekday_of(y, m, d);
    return wd == 0 || wd == 6;
}

/* ---- selection set ---- */

static int sel_index(app_t *s, int ymd) {
    for (int i = 0; i < s->sel_count; i++)
        if (s->sel[i] == ymd) return i;
    return -1;
}
static int cmp_int(const void *a, const void *b) {
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}
static void sel_add(app_t *s, int ymd) {
    if (sel_index(s, ymd) >= 0) return;
    if (s->sel_count == s->sel_cap) {
        s->sel_cap = s->sel_cap ? s->sel_cap * 2 : 16;
        s->sel = realloc(s->sel, sizeof(int) * (size_t)s->sel_cap);
    }
    s->sel[s->sel_count++] = ymd;
    qsort(s->sel, (size_t)s->sel_count, sizeof(int), cmp_int);
}
static void sel_remove(app_t *s, int ymd) {
    int i = sel_index(s, ymd);
    if (i < 0) return;
    memmove(&s->sel[i], &s->sel[i + 1], sizeof(int) * (size_t)(s->sel_count - i - 1));
    s->sel_count--;
}
static void sel_toggle(app_t *s, int ymd) {
    if (sel_index(s, ymd) >= 0) sel_remove(s, ymd);
    else                        sel_add(s, ymd);
}

/* ---- calendar navigation ---- */

static void cursor_add_days(app_t *s, int delta) {
    struct tm t;
    memset(&t, 0, sizeof(t));
    t.tm_year = s->cur_year - 1900;
    t.tm_mon  = s->cur_month;
    t.tm_mday = s->cur_day + delta;
    t.tm_hour = 12;
    mktime(&t);
    s->cur_year  = t.tm_year + 1900;
    s->cur_month = t.tm_mon;
    s->cur_day   = t.tm_mday;
    s->view_year  = s->cur_year;
    s->view_month = s->cur_month;
}

static void change_month(app_t *s, int delta) {
    s->view_month += delta;
    while (s->view_month < 0)  { s->view_month += 12; s->view_year--; }
    while (s->view_month > 11) { s->view_month -= 12; s->view_year++; }
    int dim = days_in_month(s->view_year, s->view_month);
    if (s->cur_day > dim) s->cur_day = dim;
    s->cur_year  = s->view_year;
    s->cur_month = s->view_month;
}

static void select_all_workdays(app_t *s) {
    int dim = days_in_month(s->view_year, s->view_month);
    for (int d = 1; d <= dim; d++)
        if (!is_weekend(s->view_year, s->view_month, d))
            sel_add(s, to_ymd(s->view_year, s->view_month, d));
}

/* ============================ rendering ============================== */

/* UTF-8 box-drawing pieces (explicit bytes so they're compiler-charset safe). */
#define BX_TL "\xe2\x94\x8c"   /* ┌ */
#define BX_TR "\xe2\x94\x90"   /* ┐ */
#define BX_BL "\xe2\x94\x94"   /* └ */
#define BX_BR "\xe2\x94\x98"   /* ┘ */
#define BX_H  "\xe2\x94\x80"   /* ─ */
#define BX_V  "\xe2\x94\x82"   /* │ */
#define BX_ML "\xe2\x94\x9c"   /* ├ */
#define BX_MR "\xe2\x94\xa4"   /* ┤ */

/* One framed content row: │ <inner clipped/padded to interior width> │ */
static void box_line(sb_t *sb, int row, int cols, const char *inner) {
    int interior = cols - 2;
    if (interior < 0) interior = 0;
    sb_addf(sb, "\x1b[%d;1H" C_RESET BX_V, row);
    int used = sb_add_clip(sb, inner, interior);
    for (int i = used; i < interior; i++) sb_add(sb, " ");
    sb_add(sb, C_RESET BX_V);
}

/* Content row drawn only if within [.. end]; the row counter always advances. */
static void cline(sb_t *sb, int *row, int end, int cols, const char *inner) {
    if (*row <= end) box_line(sb, *row, cols, inner);
    (*row)++;
}

/* Top border with an embedded title; fills the full width with ─. */
static void box_top(sb_t *sb, int row, int cols, const char *title) {
    int interior = cols - 2;
    char seg[256];
    snprintf(seg, sizeof(seg), BX_H " " C_BOLD C_CYAN "%s" C_RESET " ", title);
    sb_addf(sb, "\x1b[%d;1H" C_RESET BX_TL, row);
    int used = sb_add_clip(sb, seg, interior);
    for (int i = used; i < interior; i++) sb_add(sb, BX_H);
    sb_add(sb, BX_TR);
}

static void box_rule(sb_t *sb, int row, int cols,
                     const char *l, const char *r) {
    int interior = cols - 2;
    sb_addf(sb, "\x1b[%d;1H" C_RESET "%s", row, l);
    for (int i = 0; i < interior; i++) sb_add(sb, BX_H);
    sb_add(sb, r);
}

/* Compose a focusable inner line: "> " marker + highlight when focused. */
static const char *focus_inner(char *buf, size_t n, int focused, const char *text) {
    if (focused) snprintf(buf, n, "  " C_BOLD C_CYAN "> %s" C_RESET, text);
    else         snprintf(buf, n, "    %s", text);
    return buf;
}

static void render_calendar(app_t *s, sb_t *sb, int *row, int end, int cols) {
    int focused = (s->focus == FOCUS_CALENDAR);
    int y = s->view_year, m = s->view_month;

    char hdr[256];
    snprintf(hdr, sizeof(hdr),
             "  CALENDAR      %s< %04d-%02d >%s   [a] all  [c] clear",
             focused ? C_BOLD C_CYAN : C_GRAY, y, m + 1, C_RESET);
    cline(sb, row, end, cols, hdr);
    cline(sb, row, end, cols, "    " C_GRAY " Su  Mo  Tu  We  Th  Fr  Sa" C_RESET);

    int fw  = weekday_of(y, m, 1);
    int dim = days_in_month(y, m);
    int day = 1;

    for (int week = 0; week < 6 && day <= dim; week++) {
        char line[512];
        size_t p = 0;
        p += (size_t)snprintf(line + p, sizeof(line) - p, "    ");

        for (int col = 0; col < 7; col++) {
            if ((week == 0 && col < fw) || day > dim) {
                p += (size_t)snprintf(line + p, sizeof(line) - p, "    ");
                continue;
            }
            int weekend  = (col == 0 || col == 6);
            int selected = sel_index(s, to_ymd(y, m, day)) >= 0;
            int cursor   = (s->cur_year == y && s->cur_month == m && s->cur_day == day);
            int today    = (s->today_year == y && s->today_month == m && s->today_day == day);
            char lb = cursor ? '[' : ' ';
            char rb = cursor ? ']' : ' ';

            const char *pre = "", *post = "";
            if (cursor && focused) { pre = C_REV;          post = C_RESET; }
            else if (selected)     { pre = C_GREEN C_BOLD; post = C_RESET; }
            else if (today)        { pre = C_CYAN C_UNDER; post = C_RESET; }
            else if (weekend)      { pre = C_GRAY;         post = C_RESET; }

            p += (size_t)snprintf(line + p, sizeof(line) - p,
                                  "%s%c%2d%c%s", pre, lb, day, rb, post);
            day++;
        }
        cline(sb, row, end, cols, line);
    }
}

static void render_main(app_t *s, sb_t *sb) {
    int rows, cols;
    term_get_size(&rows, &cols);
    if (cols < 24) cols = 24;
    if (rows < 12) rows = 12;

    int help_row    = rows - 1;
    int status_row  = rows - 2;
    int sep_row     = rows - 3;
    int content_end = rows - 4;

    char b[640], inner[768];

    box_top(sb, 1, cols, "firefliesChicultureAutoWorker  -  Auto Quiz Worker");

    int r = 2;
    cline(sb, &r, content_end, cols, "");

    cline(sb, &r, content_end, cols, C_GRAY "  ACCOUNTS" C_RESET);
    snprintf(b, sizeof(b), "[%s] Student   %s",
             FLAG_HAS(s->flags, F_USER_VALID) ? "OK" : "--",
             FLAG_HAS(s->flags, F_USER_VALID) ? s->user_name : "not logged in");
    cline(sb, &r, content_end, cols,
          focus_inner(inner, sizeof(inner), s->focus == FOCUS_STUDENT, b));
    snprintf(b, sizeof(b), "[%s] Admin     %s",
             FLAG_HAS(s->flags, F_ADMIN_VALID) ? "OK" : "--",
             FLAG_HAS(s->flags, F_ADMIN_VALID) ? s->admin_name : "not logged in");
    cline(sb, &r, content_end, cols,
          focus_inner(inner, sizeof(inner), s->focus == FOCUS_ADMIN, b));

    cline(sb, &r, content_end, cols, "");
    cline(sb, &r, content_end, cols, C_GRAY "  OPTIONS" C_RESET);
    snprintf(b, sizeof(b), "[%s] Auto-submit extra reading", FLAG_HAS(s->flags, F_EXTRA_READ) ? "x" : " ");
    cline(sb, &r, content_end, cols,
          focus_inner(inner, sizeof(inner), s->focus == FOCUS_EXTRA, b));
    snprintf(b, sizeof(b), "[%s] Use admin answers for full marks%s",
             FLAG_HAS(s->flags, F_ADMIN_ANS) ? "x" : " ",
             FLAG_HAS(s->flags, F_ADMIN_VALID) ? "" : "   (needs admin login)");
    cline(sb, &r, content_end, cols,
          focus_inner(inner, sizeof(inner), s->focus == FOCUS_ADMIN_ANS, b));

    cline(sb, &r, content_end, cols, "");
    render_calendar(s, sb, &r, content_end, cols);

    cline(sb, &r, content_end, cols, "");
    {
        char sel[640];
        size_t p = (size_t)snprintf(sel, sizeof(sel), "  SELECTED %d:  ", s->sel_count);
        int shown = s->sel_count > 8 ? 8 : s->sel_count;
        for (int i = 0; i < shown && p < sizeof(sel) - 8; i++) {
            int ymd = s->sel[i];
            p += (size_t)snprintf(sel + p, sizeof(sel) - p, "%02d-%02d ",
                                  (ymd / 100) % 100, ymd % 100);
        }
        if (s->sel_count > shown)
            snprintf(sel + p, sizeof(sel) - p, "+%d", s->sel_count - shown);
        cline(sb, &r, content_end, cols, sel);
    }

    while (r <= content_end) cline(sb, &r, content_end, cols, "");

    box_rule(sb, sep_row, cols, BX_ML, BX_MR);

    const char *color =
        FLAG_HAS(s->status_type, ST_ERROR)   ? C_RED :
        FLAG_HAS(s->status_type, ST_SUCCESS) ? C_GREEN :
        FLAG_HAS(s->status_type, ST_LOADING) ? C_YELLOW : C_RESET;
    snprintf(b, sizeof(b), "  %sSTATUS: %s" C_RESET, color, s->status);
    box_line(sb, status_row, cols, b);

    box_line(sb, help_row, cols, C_GRAY
        "  [Tab] move  [Enter] act  [arrows] calendar  [d] logout  [r] run  [q] quit"
        C_RESET);

    box_rule(sb, rows, cols, BX_BL, BX_BR);
}

static void render_modal(app_t *s, sb_t *sb) {
    int rows, cols;
    term_get_size(&rows, &cols);
    if (cols < 24) cols = 24;
    if (rows < 12) rows = 12;

    modal_t *m = &s->modal;
    int help_row    = rows - 1;
    int content_end = rows - 2;

    box_top(sb, 1, cols, FLAG_HAS(m->flags, M_ADMIN) ? "ADMIN LOGIN" : "STUDENT LOGIN");

    char masked[256];
    size_t pl = strlen(m->pass);
    size_t mn = pl < sizeof(masked) - 1 ? pl : sizeof(masked) - 1;
    for (size_t i = 0; i < mn; i++) masked[i] = '*';
    masked[mn] = '\0';

    int r = 2;
    char b[512];
    cline(sb, &r, content_end, cols, "");
    cline(sb, &r, content_end, cols,
          FLAG_HAS(m->flags, M_ADMIN)
            ? "  Log in with an admin-rights account (used only to read correct answers)."
            : "  Log in with the student account that submits the quizzes.");
    cline(sb, &r, content_end, cols, "");
    snprintf(b, sizeof(b), "  %sEmail   : %s%s",
             !FLAG_HAS(m->flags, M_PASS) ? C_BOLD C_CYAN : "", m->email, !FLAG_HAS(m->flags, M_PASS) ? "_" : "");
    cline(sb, &r, content_end, cols, b);
    snprintf(b, sizeof(b), "  %sPassword: %s%s",
             FLAG_HAS(m->flags, M_PASS) ? C_BOLD C_CYAN : "", masked, FLAG_HAS(m->flags, M_PASS) ? "_" : "");
    cline(sb, &r, content_end, cols, b);
    cline(sb, &r, content_end, cols, "");
    if (m->msg[0]) {
        snprintf(b, sizeof(b), "  " C_YELLOW "%s" C_RESET, m->msg);
        cline(sb, &r, content_end, cols, b);
    }
    while (r <= content_end) cline(sb, &r, content_end, cols, "");

    box_line(sb, help_row, cols, C_GRAY
             "  [Tab] switch field   [Enter] submit   [Esc] cancel" C_RESET);
    box_rule(sb, rows, cols, BX_BL, BX_BR);
}

/* Minimum terminal size the layout needs without clipping essential rows. */
#define MIN_COLS 72
#define MIN_ROWS 24

static int too_small(int rows, int cols) {
    return rows < MIN_ROWS || cols < MIN_COLS;
}

/* Centered "please enlarge" prompt shown when the window is too small. */
static void render_too_small(sb_t *sb, int rows, int cols) {
    sb_add(sb, "\x1b[2J");
    const char *l1 = "Terminal window too small";
    char l2[128];
    snprintf(l2, sizeof(l2), "Resize to at least %dx%d  (now %dx%d)",
             MIN_COLS, MIN_ROWS, cols, rows);

    int r = rows / 2;
    int c1 = (cols - (int)strlen(l1)) / 2; if (c1 < 1) c1 = 1;
    int c2 = (cols - (int)strlen(l2)) / 2; if (c2 < 1) c2 = 1;
    sb_addf(sb, "\x1b[%d;%dH" C_BOLD C_YELLOW "%s" C_RESET, r,     c1, l1);
    sb_addf(sb, "\x1b[%d;%dH" C_GRAY "%s" C_RESET,          r + 1, c2, l2);
}

static void render(app_t *s) {
    int rows, cols;
    term_get_size(&rows, &cols);

    sb_t sb = {0};
    if (FLAG_HAS(s->flags, F_FORCE_CLEAR)) { sb_add(&sb, "\x1b[2J"); FLAG_CLR(s->flags, F_FORCE_CLEAR); }
    sb_add(&sb, "\x1b[H");
    if      (too_small(rows, cols)) render_too_small(&sb, rows, cols);
    else if (FLAG_HAS(s->modal.flags, M_ACTIVE)) render_modal(s, &sb);
    else                            render_main(s, &sb);
    term_write(sb.p, sb.len);
    free(sb.p);
}

/* ============================ actions =============================== */

static int validate_session(session_t *sess, char *name_out) {
    name_out[0] = '\0';
    if (sess->count == 0) return 0;

    char *err = NULL;
    char *name = app_check_session(sess, &err);
    if (name) {
        snprintf(name_out, 256, "%s", name);
        free(name);
        return 1;
    }
    free(err);
    return 0;
}

static void logout(app_t *s, int is_admin) {
    if (is_admin) {
        session_free(&s->admin);
        s->admin_name[0] = '\0';
        FLAG_CLR(s->flags, F_ADMIN_VALID | F_ADMIN_ANS);
    } else {
        session_free(&s->user);
        s->user_name[0] = '\0';
        FLAG_CLR(s->flags, F_USER_VALID);
    }
    config_save(&s->user, &s->admin);
    set_status(s, ST_INFO, "Logged out of %s account",
               is_admin ? "admin" : "student");
}

static int can_run(app_t *s, const char **why) {
    if (!FLAG_HAS(s->flags, F_USER_VALID)) { *why = "Student login required"; return 0; }
    if (FLAG_HAS(s->flags, F_ADMIN_ANS) && !FLAG_HAS(s->flags, F_ADMIN_VALID)) {
        *why = "Admin login required for admin answers"; return 0;
    }
    if (s->sel_count == 0) { *why = "Select at least one date"; return 0; }
    return 1;
}

/* done_ok < 0 while running; >= 0 draws the "Done: x/y" footer + prompt. */
static void render_run(app_t *s, int n, int *ymds, unsigned *st, char **res,
                       int active, int done_ok) {
    (void)s;
    int rows, cols;
    term_get_size(&rows, &cols);

    if (too_small(rows, cols)) {
        sb_t sb = {0};
        render_too_small(&sb, rows, cols);
        term_write(sb.p, sb.len);
        free(sb.p);
        return;
    }

    int help_row    = rows - 1;
    int content_end = rows - 2;

    sb_t sb = {0};
    box_top(&sb, 1, cols, "Running quizzes");

    int r = 2;
    cline(&sb, &r, content_end, cols, "");
    for (int i = 0; i < n; i++) {
        const char *icon, *col;
        switch (st[i]) {
        case RUN_OK:      icon = "OK  "; col = C_GREEN;  break;
        case RUN_FAIL:    icon = "FAIL"; col = C_RED;    break;
        case RUN_RUNNING: icon = ">>  "; col = C_YELLOW; break;
        default: icon = " .  "; col = C_GRAY;   break;
        }
        char b[640];
        int ymd = ymds[i];
        snprintf(b, sizeof(b), "  %s[%s]" C_RESET " %04d-%02d-%02d  %s%s",
                 col, icon,
                 ymd / 10000, (ymd / 100) % 100, ymd % 100,
                 (i == active) ? C_BOLD : "",
                 res[i] ? res[i] : "");
        cline(&sb, &r, content_end, cols, b);
    }
    while (r <= content_end) cline(&sb, &r, content_end, cols, "");

    if (done_ok >= 0) {
        char f[128];
        snprintf(f, sizeof(f),
                 C_BOLD "  Done: %d/%d succeeded. Press any key to continue..." C_RESET,
                 done_ok, n);
        box_line(&sb, help_row, cols, f);
    } else {
        box_line(&sb, help_row, cols, C_GRAY "  Working..." C_RESET);
    }
    box_rule(&sb, rows, cols, BX_BL, BX_BR);

    term_write(sb.p, sb.len);
    free(sb.p);
}

static void run_tasks(app_t *s) {
    int n = s->sel_count;
    int  *ymds = malloc(sizeof(int) * (size_t)n);
    char **res = calloc((size_t)n, sizeof(char *));
    unsigned *st = calloc((size_t)n, sizeof(unsigned));
    memcpy(ymds, s->sel, sizeof(int) * (size_t)n);

    int ok = 0;
    for (int i = 0; i < n; i++) {
        st[i] = RUN_RUNNING;                     /* running */
        render_run(s, n, ymds, st, res, i, -1);

        int option = quiz_option_pack(ymds[i], FLAG_HAS(s->flags, F_ADMIN_ANS),
                                     FLAG_HAS(s->flags, F_EXTRA_READ));
        char *err = NULL;
        char *r = app_auto_quiz(option, &s->user, &s->admin, &err);
        if (r) { st[i] = RUN_OK; res[i] = r; ok++; }
        else   { st[i] = RUN_FAIL; res[i] = err ? err : strdup("failed"); }
        render_run(s, n, ymds, st, res, -1, -1);
    }

    /* show the summary and wait for a key, re-rendering on resize */
    render_run(s, n, ymds, st, res, -1, ok);
    int k;
    while ((k = term_read_key()) == KEY_RESIZE) {
        term_write("\x1b[2J", 4);
        render_run(s, n, ymds, st, res, -1, ok);
    }

    for (int i = 0; i < n; i++) free(res[i]);
    free(res);
    free(st);
    free(ymds);

    s->sel_count = 0;
    set_status(s, ok == n ? ST_SUCCESS : ST_ERROR,
               "Done: %d/%d quizzes succeeded", ok, n);
}

static void try_run(app_t *s) {
    const char *why = NULL;
    if (can_run(s, &why)) run_tasks(s);
    else set_status(s, ST_ERROR, "%s", why);
}

/* ============================ modal logic ============================ */

static void modal_open(app_t *s, int is_admin) {
    modal_t *m = &s->modal;
    memset(m, 0, sizeof(*m));
    FLAG_SET(m->flags, M_ACTIVE);
    FLAG_PUT(m->flags, M_ADMIN, is_admin);
}

static void modal_submit(app_t *s) {
    modal_t *m = &s->modal;
    if (!m->email[0] || !m->pass[0]) {
        snprintf(m->msg, sizeof(m->msg), "Email and password are required");
        return;
    }

    snprintf(m->msg, sizeof(m->msg), "Logging in...");
    render(s);

    session_t ns = {0};
    char *err = NULL;
    if (app_login(m->email, m->pass, &ns, &err) < 0) {
        snprintf(m->msg, sizeof(m->msg), "Login failed: %s", err ? err : "unknown");
        free(err);
        return;
    }

    char name[256];
    int valid = validate_session(&ns, name);

    if (FLAG_HAS(m->flags, M_ADMIN)) {
        session_free(&s->admin);
        s->admin = ns;
        snprintf(s->admin_name, sizeof(s->admin_name), "%s", name);
        FLAG_PUT(s->flags, F_ADMIN_VALID, valid);
        if (!valid) FLAG_CLR(s->flags, F_ADMIN_ANS);
    } else {
        session_free(&s->user);
        s->user = ns;
        snprintf(s->user_name, sizeof(s->user_name), "%s", name);
        FLAG_PUT(s->flags, F_USER_VALID, valid);
    }

    config_save(&s->user, &s->admin);
    FLAG_CLR(m->flags, M_ACTIVE);
    set_status(s, ST_SUCCESS, "%s logged in: %s",
               FLAG_HAS(m->flags, M_ADMIN) ? "Admin" : "Student",
               valid ? name : "(session not verified)");
}

static void handle_modal_key(app_t *s, int key) {
    modal_t *m = &s->modal;
    char *field = FLAG_HAS(m->flags, M_PASS) ? m->pass : m->email;
    size_t flen = strlen(field);

    switch (key) {
    case KEY_ESC:
        FLAG_CLR(m->flags, M_ACTIVE);
        break;
    case KEY_ENTER:
        modal_submit(s);
        break;
    case KEY_TAB:
    case KEY_UP:
    case KEY_DOWN:
        FLAG_TOG(m->flags, M_PASS);
        break;
    case KEY_BACKSPACE:
        if (flen > 0) field[flen - 1] = '\0';
        break;
    default:
        if (key >= 32 && key < 127 && flen < 254) {
            field[flen] = (char)key;
            field[flen + 1] = '\0';
        }
        break;
    }
}

/* ============================ main keys ============================== */

static void activate(app_t *s) {
    switch (s->focus) {
    case FOCUS_STUDENT:   modal_open(s, 0); break;
    case FOCUS_ADMIN:     modal_open(s, 1); break;
    case FOCUS_EXTRA:     FLAG_TOG(s->flags, F_EXTRA_READ); break;
    case FOCUS_ADMIN_ANS:
        if (FLAG_HAS(s->flags, F_ADMIN_VALID)) FLAG_TOG(s->flags, F_ADMIN_ANS);
        else set_status(s, ST_ERROR, "Admin login required for admin answers");
        break;
    case FOCUS_CALENDAR:
        if (is_weekend(s->cur_year, s->cur_month, s->cur_day))
            set_status(s, ST_ERROR, "Weekends cannot be selected");
        else
            sel_toggle(s, to_ymd(s->cur_year, s->cur_month, s->cur_day));
        break;
    }
}

static void focus_step(app_t *s, int dir) {
    if (dir > 0) { s->focus <<= 1; if (s->focus > FOCUS_LAST)  s->focus = FOCUS_FIRST; }
    else         { s->focus >>= 1; if (s->focus < FOCUS_FIRST) s->focus = FOCUS_LAST;  }
}

static void handle_main_key(app_t *s, int key) {
    int in_cal = (s->focus == FOCUS_CALENDAR);

    switch (key) {
    case 'q': case 'Q': case KEY_ESC: case KEY_CTRL_C:
        FLAG_SET(s->flags, F_QUIT); break;

    case KEY_TAB:       focus_step(s, 1);  break;
    case KEY_SHIFT_TAB: focus_step(s, -1); break;

    case KEY_UP:    if (in_cal) cursor_add_days(s, -7); else focus_step(s, -1); break;
    case KEY_DOWN:  if (in_cal) cursor_add_days(s,  7); else focus_step(s,  1); break;
    case KEY_LEFT:  if (in_cal) cursor_add_days(s, -1); break;
    case KEY_RIGHT: if (in_cal) cursor_add_days(s,  1); break;

    case KEY_ENTER:
    case ' ':       activate(s); break;

    case 'r': case 'R': try_run(s); break;

    case 'd': case 'D': case KEY_DELETE:
        if (s->focus == FOCUS_STUDENT) logout(s, 0);
        else if (s->focus == FOCUS_ADMIN) logout(s, 1);
        break;

    case ',': case '<': case KEY_PGUP:
        if (in_cal) change_month(s, -1); break;
    case '.': case '>': case KEY_PGDN:
        if (in_cal) change_month(s,  1); break;

    case 'a': case 'A':
        if (in_cal) { select_all_workdays(s);
                      set_status(s, ST_INFO, "Selected all workdays this month"); }
        break;
    case 'c': case 'C':
        if (in_cal) { s->sel_count = 0; set_status(s, ST_INFO, "Cleared selection"); }
        break;
    }
}

/* ============================ entry point =========================== */

int tui_run(void) {
    if (!term_is_tty()) {
        fprintf(stderr,
                "firefliesChicultureAutoWorker requires an interactive terminal.\n");
        return 1;
    }

    app_t s;
    memset(&s, 0, sizeof(s));
    FLAG_SET(s.flags, F_EXTRA_READ);
    s.focus = FOCUS_STUDENT;

    /* today / initial calendar position */
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    s.today_year  = s.cur_year  = s.view_year  = lt->tm_year + 1900;
    s.today_month = s.cur_month = s.view_month = lt->tm_mon;
    s.today_day   = s.cur_day   = lt->tm_mday;

    /* load + validate persisted sessions (blocking network calls) */
    config_load(&s.user, &s.admin);
    if (s.user.count || s.admin.count) {
        printf("Validating saved sessions...\n");
        fflush(stdout);
        FLAG_PUT(s.flags, F_USER_VALID,  validate_session(&s.user,  s.user_name));
        FLAG_PUT(s.flags, F_ADMIN_VALID, validate_session(&s.admin, s.admin_name));
    }
    set_status(&s, ST_INFO, "Ready. Log in and pick quiz dates.");

    term_init();
    while (!FLAG_HAS(s.flags, F_QUIT)) {
        render(&s);
        int key = term_read_key();
        if (key == KEY_RESIZE) { FLAG_SET(s.flags, F_FORCE_CLEAR); continue; }
        if (key == KEY_NONE)   continue;
        if (FLAG_HAS(s.modal.flags, M_ACTIVE)) handle_modal_key(&s, key);
        else                handle_main_key(&s, key);
    }
    term_shutdown();

    config_save(&s.user, &s.admin);
    session_free(&s.user);
    session_free(&s.admin);
    free(s.sel);
    return 0;
}
