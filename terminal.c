#include "terminal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Sequences shared by both platforms: enter/leave the alternate screen buffer,
 * show/hide the cursor, and disable/restore auto-wrap (DECAWM). Auto-wrap must
 * be OFF so a line wider than the terminal is clipped at the right margin
 * instead of wrapping — wrapping on the last row scrolls the whole frame. */
#define ENTER_TUI "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[2J"
#define LEAVE_TUI "\x1b[?7h\x1b[?25h\x1b[?1049l"

static int g_active = 0;

/* ===================================================================== */
#ifdef _WIN32
/* ===================================================================== */

#include <windows.h>
#include <io.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
  #define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
  #define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif
#ifndef ENABLE_EXTENDED_FLAGS
  #define ENABLE_EXTENDED_FLAGS 0x0080
#endif

static DWORD g_out_mode = 0;
static DWORD g_in_mode  = 0;
static int   g_in_saved = 0;
static UINT  g_out_cp   = 0;

void term_init(void) {
    if (g_active) return;

    g_out_cp = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetConsoleMode(hOut, &g_out_mode)) {
        SetConsoleMode(hOut, g_out_mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING
                                        | DISABLE_NEWLINE_AUTO_RETURN);
    }

    /* Raw input via ReadConsoleInput: deliver key + window-resize events,
     * no line buffering/echo, and disable quick-edit (which would pause us). */
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    g_in_saved = GetConsoleMode(hIn, &g_in_mode) ? 1 : 0;
    SetConsoleMode(hIn, ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS);

    fputs(ENTER_TUI, stdout);
    fflush(stdout);
    g_active = 1;
}

void term_shutdown(void) {
    if (!g_active) return;
    g_active = 0;

    fputs(LEAVE_TUI, stdout);
    fflush(stdout);

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (g_out_mode) SetConsoleMode(hOut, g_out_mode);
    if (g_out_cp)   SetConsoleOutputCP(g_out_cp);
    if (g_in_saved) SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), g_in_mode);
}

void term_get_size(int *rows, int *cols) {
    CONSOLE_SCREEN_BUFFER_INFO csbi;
    if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
        *cols = csbi.srWindow.Right  - csbi.srWindow.Left + 1;
        *rows = csbi.srWindow.Bottom - csbi.srWindow.Top  + 1;
    } else {
        *rows = 24;
        *cols = 80;
    }
    if (*rows < 1) *rows = 24;
    if (*cols < 1) *cols = 80;
}

int term_read_key(void) {
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    for (;;) {
        INPUT_RECORD rec;
        DWORD n = 0;
        if (!ReadConsoleInput(hIn, &rec, 1, &n) || n == 0) return KEY_NONE;

        if (rec.EventType == WINDOW_BUFFER_SIZE_EVENT) return KEY_RESIZE;
        if (rec.EventType != KEY_EVENT || !rec.Event.KeyEvent.bKeyDown) continue;

        KEY_EVENT_RECORD *k = &rec.Event.KeyEvent;
        WORD  vk  = k->wVirtualKeyCode;
        DWORD cks = k->dwControlKeyState;

        switch (vk) {
        case VK_UP:     return KEY_UP;
        case VK_DOWN:   return KEY_DOWN;
        case VK_LEFT:   return KEY_LEFT;
        case VK_RIGHT:  return KEY_RIGHT;
        case VK_PRIOR:  return KEY_PGUP;
        case VK_NEXT:   return KEY_PGDN;
        case VK_HOME:   return KEY_HOME;
        case VK_END:    return KEY_END;
        case VK_DELETE: return KEY_DELETE;
        case VK_RETURN: return KEY_ENTER;
        case VK_BACK:   return KEY_BACKSPACE;
        case VK_ESCAPE: return KEY_ESC;
        case VK_TAB:    return (cks & SHIFT_PRESSED) ? KEY_SHIFT_TAB : KEY_TAB;
        default: break;
        }

        char ch = k->uChar.AsciiChar;
        if (ch == 3) return KEY_CTRL_C;
        if ((cks & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) && vk == 'C')
            return KEY_CTRL_C;
        if ((unsigned char)ch >= 32 && (unsigned char)ch < 127)
            return (unsigned char)ch;
        /* modifier-only or dead key: keep waiting */
    }
}

void term_write(const char *buf, size_t len) {
    fwrite(buf, 1, len, stdout);
    fflush(stdout);
}

int term_is_tty(void) {
    return _isatty(_fileno(stdin)) && _isatty(_fileno(stdout));
}

/* ===================================================================== */
#else  /* POSIX */
/* ===================================================================== */

#include <unistd.h>
#include <termios.h>
#include <signal.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/select.h>

static struct termios g_orig;
static volatile sig_atomic_t g_resized = 0;

static void on_signal(int sig) {
    term_shutdown();
    signal(sig, SIG_DFL);
    raise(sig);
}

static void on_winch(int sig) {
    (void)sig;
    g_resized = 1;
}

void term_init(void) {
    if (g_active) return;

    tcgetattr(STDIN_FILENO, &g_orig);

    struct termios raw = g_orig;
    raw.c_lflag &= ~(unsigned)(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_iflag &= ~(unsigned)(IXON | ICRNL | BRKINT | INPCK | ISTRIP);
    raw.c_oflag &= ~(unsigned)(OPOST);
    raw.c_cflag |= (unsigned)CS8;
    raw.c_cc[VMIN]  = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);

    atexit(term_shutdown);
    signal(SIGINT,  on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGHUP,  on_signal);

    /* SIGWINCH must interrupt the blocking read (no SA_RESTART) so a resize
     * is reported promptly as KEY_RESIZE instead of waiting for a keypress. */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_winch;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGWINCH, &sa, NULL);

    term_write(ENTER_TUI, sizeof(ENTER_TUI) - 1);
    g_active = 1;
}

void term_shutdown(void) {
    if (!g_active) return;
    g_active = 0;
    term_write(LEAVE_TUI, sizeof(LEAVE_TUI) - 1);
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig);
}

void term_get_size(int *rows, int *cols) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0) {
        *rows = ws.ws_row;
        *cols = ws.ws_col;
    } else {
        *rows = 24;
        *cols = 80;
    }
    if (*rows < 1) *rows = 24;
    if (*cols < 1) *cols = 80;
}

/* Read one byte. timeout_ms < 0 blocks indefinitely; returns 1 on success. */
static int read_byte(char *out, int timeout_ms) {
    if (timeout_ms >= 0) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);
        struct timeval tv;
        tv.tv_sec  = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        if (select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) <= 0) return 0;
    }
    return read(STDIN_FILENO, out, 1) == 1;
}

int term_read_key(void) {
    /* Block for the first byte, but surface a pending resize first and let
     * SIGWINCH interrupt the wait. */
    if (g_resized) { g_resized = 0; return KEY_RESIZE; }

    char c;
    for (;;) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);
        int r = select(STDIN_FILENO + 1, &fds, NULL, NULL, NULL);
        if (r > 0) break;
        if (r < 0 && errno == EINTR) {
            if (g_resized) { g_resized = 0; return KEY_RESIZE; }
            continue;                      /* some other signal: retry */
        }
        return KEY_NONE;
    }
    if (read(STDIN_FILENO, &c, 1) != 1) return KEY_NONE;

    if (c == '\x1b') {
        char a;
        if (!read_byte(&a, 50)) return KEY_ESC;   /* lone ESC */

        if (a == '[' || a == 'O') {
            char b;
            if (!read_byte(&b, 50)) return KEY_ESC;

            if (b >= '0' && b <= '9') {
                char t;
                if (!read_byte(&t, 50)) return KEY_ESC;
                if (t == '~') {
                    switch (b) {
                    case '1': case '7': return KEY_HOME;
                    case '4': case '8': return KEY_END;
                    case '3': return KEY_DELETE;
                    case '5': return KEY_PGUP;
                    case '6': return KEY_PGDN;
                    }
                }
                return KEY_ESC;
            }
            switch (b) {
            case 'A': return KEY_UP;
            case 'B': return KEY_DOWN;
            case 'C': return KEY_RIGHT;
            case 'D': return KEY_LEFT;
            case 'H': return KEY_HOME;
            case 'F': return KEY_END;
            case 'Z': return KEY_SHIFT_TAB;
            }
        }
        return KEY_ESC;
    }

    switch ((unsigned char)c) {
    case '\r': case '\n': return KEY_ENTER;
    case '\t': return KEY_TAB;
    case 127:  case 8:    return KEY_BACKSPACE;
    case 3:    return KEY_CTRL_C;
    }
    if ((unsigned char)c >= 32 && (unsigned char)c < 127) return (unsigned char)c;
    return KEY_NONE;
}

void term_write(const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(STDOUT_FILENO, buf + off, len - off);
        if (n <= 0) break;
        off += (size_t)n;
    }
}

int term_is_tty(void) {
    return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);
}

#endif
