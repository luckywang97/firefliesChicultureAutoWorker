#ifndef TERMINAL_H
#define TERMINAL_H

#include <stddef.h>

/* Logical key codes. Printable ASCII keys (0x20..0x7E) are returned as their
 * own char value; everything else uses the named constants below (>= 256 so
 * they never collide with a printable byte). */
enum {
    KEY_NONE = 0,
    KEY_ENTER = 256,
    KEY_ESC,
    KEY_TAB,
    KEY_SHIFT_TAB,
    KEY_BACKSPACE,
    KEY_DELETE,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PGUP,
    KEY_PGDN,
    KEY_CTRL_C,
    KEY_RESIZE        /* terminal window was resized; caller should re-render */
};

/* Enter/leave full-screen raw mode (alternate screen buffer, hidden cursor,
 * no echo, no line buffering). term_shutdown is idempotent and also runs on
 * exit / fatal signals so the terminal is always restored. */
void term_init(void);
void term_shutdown(void);

/* Current terminal size in character cells. Falls back to 80x24. */
void term_get_size(int *rows, int *cols);

/* Blocking read of a single logical key. */
int  term_read_key(void);

/* Write a fully-composed frame (raw bytes, may contain ANSI escapes). */
void term_write(const char *buf, size_t len);

/* True (1) if stdin/stdout are an interactive terminal. */
int  term_is_tty(void);

#endif /* TERMINAL_H */
