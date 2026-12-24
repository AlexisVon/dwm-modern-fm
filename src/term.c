#include "term.h"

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

static struct termios g_orig_tios;
static int g_raw_active = 0;
static volatile sig_atomic_t g_resized = 0;
static volatile sig_atomic_t g_terminated = 0;

static void on_winch(int sig) {
    (void) sig;
    g_resized = 1;
}

static void on_term(int sig) {
    (void) sig;
    g_terminated = 1;
}

static void write_all(int fd, const char* buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        off += (size_t) n;
    }
}

static int is_dwm_st(const char* term) {
    const char* base = strrchr(term, '/');
    base = base ? base + 1 : term;
    return strcmp(base, "dwm-st") == 0 || strcmp(base, "st") == 0;
}

static int has_interactive_tty(void) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))
        return 0;
    pid_t fg = tcgetpgrp(STDIN_FILENO);
    if (fg < 0 || fg != getpgrp())
        return 0;
    if (getenv("DISPLAY")) {
        const char* tname = ttyname(STDIN_FILENO);
        if (tname && strncmp(tname, "/dev/tty", 8) == 0 && tname[8] >= '0' && tname[8] <= '9')
            return 0;
    }
    return 1;
}

void fm_bootstrap_tty(const FmConfig* cfg, int argc, char** argv) {
    if (has_interactive_tty())
        return;
    if (getenv("DWM_MODERN_FM_LAUNCHED"))
        return;

    setenv("DWM_MODERN_FM_LAUNCHED", "1", 1);

    const char* term = cfg->app_terminal[0] ? cfg->app_terminal : "dwm-st";
    char self_path[1024];
    ssize_t slen = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1);
    const char* self = (slen > 0) ? (self_path[slen] = '\0', self_path) : argv[0];

    int max_args = argc + 10;
    char** nargv = calloc((size_t) max_args, sizeof(char*));
    if (!nargv)
        return;

    int i = 0;
    nargv[i++] = (char*) term;
    if (is_dwm_st(term)) {
        nargv[i++] = "-c";
        nargv[i++] = "dwm-modern-fm";
        nargv[i++] = "-t";
        nargv[i++] = "Files";
    }
    nargv[i++] = "-e";
    nargv[i++] = (char*) self;
    for (int a = 1; a < argc; a++)
        nargv[i++] = argv[a];
    nargv[i] = NULL;

    execvp(term, nargv);
    free(nargv);
}

int fm_term_enter(void) {
    if (tcgetattr(STDIN_FILENO, &g_orig_tios) != 0)
        return -1;

    struct termios raw = g_orig_tios;
    raw.c_iflag &= ~(unsigned) (BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= ~(unsigned) (OPOST);
    raw.c_cflag |= (unsigned) (CS8);
    raw.c_lflag &= ~(unsigned) (ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;

    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0)
        return -1;

    g_raw_active = 1;

    g_terminated = 0;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_winch;
    sigaction(SIGWINCH, &sa, NULL);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    /* Alt screen + hide cursor + xterm SGR mouse any-event tracking. */
    const char* seq = "\x1b[?1049h\x1b[?25l\x1b[?1000;1003;1006h\x1b[2J";
    write_all(STDOUT_FILENO, seq, strlen(seq));
    return 0;
}

void fm_term_leave(void) {
    if (!g_raw_active)
        return;
    const char* seq = "\x1b[?1000;1003;1006l\x1b[?25h\x1b[0m\x1b[?1049l";
    write_all(STDOUT_FILENO, seq, strlen(seq));
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_tios);
    g_raw_active = 0;
}

void fm_term_size(int* cols, int* rows) {
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
    } else {
        *cols = 80;
        *rows = 24;
    }
}

int fm_term_should_quit(void) {
    return g_terminated != 0;
}

static ssize_t read_byte(unsigned char* out, int timeout_ms) {
    struct pollfd pfd = {STDIN_FILENO, POLLIN, 0};
    int r = poll(&pfd, 1, timeout_ms);
    if (r <= 0)
        return r;
    return read(STDIN_FILENO, out, 1);
}

static int parse_sgr_mouse(FmEvent* ev) {
    char buf[64];
    int len = 0;
    unsigned char ch;
    while (len < (int) sizeof(buf) - 1) {
        if (read_byte(&ch, 20) <= 0)
            return 0;
        if (ch == 'M' || ch == 'm') {
            buf[len] = '\0';
            int btn = 0, x = 0, y = 0;
            if (sscanf(buf, "%d;%d;%d", &btn, &x, &y) != 3)
                return 0;
            ev->type = FM_EV_MOUSE;
            ev->mx = x - 1;
            ev->my = y - 1;
            ev->mod = 0;
            if (btn & 4)
                ev->mod |= FM_MOD_SHIFT;
            if (btn & 8)
                ev->mod |= FM_MOD_ALT;
            if (btn & 16)
                ev->mod |= FM_MOD_CTRL;
            int base = btn & ~(4 | 8 | 16);
            if (ch == 'm')
                ev->mouse = FM_MOUSE_RELEASE;
            else if ((base & 32) != 0)
                ev->mouse = FM_MOUSE_MOVE;
            else if (base == 0)
                ev->mouse = FM_MOUSE_LEFT_PRESS;
            else if (base == 2)
                ev->mouse = FM_MOUSE_RIGHT_PRESS;
            else if (base == 64)
                ev->mouse = FM_MOUSE_WHEEL_UP;
            else if (base == 65)
                ev->mouse = FM_MOUSE_WHEEL_DOWN;
            else
                return 0;
            return 1;
        }
        buf[len++] = (char) ch;
    }
    return 0;
}

int fm_read_event(FmEvent* ev, int timeout_ms) {
    memset(ev, 0, sizeof(*ev));
    if (g_resized) {
        g_resized = 0;
        ev->type = FM_EV_RESIZE;
        return 1;
    }

    struct pollfd pfd = {STDIN_FILENO, POLLIN, 0};
    int pr = poll(&pfd, 1, timeout_ms);
    if (pr < 0) {
        if (errno == EINTR && g_resized) {
            g_resized = 0;
            ev->type = FM_EV_RESIZE;
            return 1;
        }
        return 0;
    }
    if (pr == 0)
        return 0;

    unsigned char c = 0;
    if (read(STDIN_FILENO, &c, 1) <= 0)
        return 0;

    if (c == '\x1b') {
        unsigned char b1 = 0;
        if (read_byte(&b1, 25) <= 0) {
            ev->type = FM_EV_KEY;
            ev->key = FM_KEY_ESC;
            return 1;
        }
        if (b1 == '[') {
            unsigned char b2 = 0;
            if (read_byte(&b2, 25) <= 0) {
                ev->type = FM_EV_KEY;
                ev->key = FM_KEY_ESC;
                return 1;
            }
            if (b2 == '<')
                return parse_sgr_mouse(ev);
            if (b2 == 'A') {
                ev->type = FM_EV_KEY;
                ev->key = FM_KEY_UP;
                return 1;
            }
            if (b2 == 'B') {
                ev->type = FM_EV_KEY;
                ev->key = FM_KEY_DOWN;
                return 1;
            }
            if (b2 == 'C') {
                ev->type = FM_EV_KEY;
                ev->key = FM_KEY_RIGHT;
                return 1;
            }
            if (b2 == 'D') {
                ev->type = FM_EV_KEY;
                ev->key = FM_KEY_LEFT;
                return 1;
            }
            if (b2 == 'H') {
                ev->type = FM_EV_KEY;
                ev->key = FM_KEY_HOME;
                return 1;
            }
            if (b2 == 'F') {
                ev->type = FM_EV_KEY;
                ev->key = FM_KEY_END;
                return 1;
            }
            if (b2 >= '0' && b2 <= '9') {
                char numbuf[8];
                int nlen = 0;
                numbuf[nlen++] = (char) b2;
                unsigned char ch = 0;
                while (read_byte(&ch, 25) > 0) {
                    if (ch == '~' && nlen > 0) {
                        numbuf[nlen] = '\0';
                        int code = atoi(numbuf);
                        ev->type = FM_EV_KEY;
                        if (code == 1 || code == 7)
                            ev->key = FM_KEY_HOME;
                        else if (code == 4 || code == 8)
                            ev->key = FM_KEY_END;
                        else if (code == 5)
                            ev->key = FM_KEY_PGUP;
                        else if (code == 6)
                            ev->key = FM_KEY_PGDN;
                        else if (code == 15)
                            ev->key = FM_KEY_F5;
                        else
                            return 0;
                        return 1;
                    }
                    if (ch >= 0x40 && ch <= 0x7E)
                        return 0;
                    if (nlen > 0 && ch >= '0' && ch <= '9' && nlen < (int) sizeof(numbuf) - 1)
                        numbuf[nlen++] = (char) ch;
                    else
                        nlen = -1;
                }
                return 0;
            }
        }
        return 0;
    }

    ev->type = FM_EV_KEY;
    if (c == '\r' || c == '\n')
        ev->key = FM_KEY_ENTER;
    else if (c == 127 || c == '\b')
        ev->key = FM_KEY_BACKSPACE;
    else
        ev->key = (int) c;
    return 1;
}

void fm_buf_init(FmBuf* b, size_t cap) {
    b->data = malloc(cap);
    b->len = 0;
    b->cap = b->data ? cap : 0;
}

void fm_buf_free(FmBuf* b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void buf_reserve(FmBuf* b, size_t extra) {
    if (b->len + extra <= b->cap)
        return;
    size_t ncap = b->cap ? b->cap * 2 : 4096;
    while (ncap < b->len + extra)
        ncap *= 2;
    char* nd = realloc(b->data, ncap);
    if (!nd)
        return;
    b->data = nd;
    b->cap = ncap;
}

void fm_buf_append(FmBuf* b, const char* s, size_t n) {
    buf_reserve(b, n);
    if (b->len + n <= b->cap) {
        memcpy(b->data + b->len, s, n);
        b->len += n;
    }
}

void fm_buf_appendf(FmBuf* b, const char* fmt, ...) {
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    if ((size_t) n < sizeof(tmp)) {
        fm_buf_append(b, tmp, (size_t) n);
        return;
    }
    char* dyn = malloc((size_t) n + 1);
    if (!dyn)
        return;
    va_start(ap, fmt);
    vsnprintf(dyn, (size_t) n + 1, fmt, ap);
    va_end(ap);
    fm_buf_append(b, dyn, (size_t) n);
    free(dyn);
}

void fm_buf_fg(FmBuf* b, FmRgb c) {
    fm_buf_appendf(b, "\x1b[38;2;%u;%u;%um", c.r, c.g, c.b);
}

void fm_buf_bg(FmBuf* b, FmRgb c) {
    fm_buf_appendf(b, "\x1b[48;2;%u;%u;%um", c.r, c.g, c.b);
}

void fm_buf_reset(FmBuf* b) {
    fm_buf_append(b, "\x1b[0m", 4);
}

void fm_buf_move(FmBuf* b, int row, int col) {
    fm_buf_appendf(b, "\x1b[%d;%dH", row + 1, col + 1);
}

static int utf8_char_cols(uint32_t cp) {
    if (cp == 0)
        return 0;
    if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0))
        return 0;
    /* East Asian wide/fullwidth ranges covering CJK ideographs and symbols. */
    if ((cp >= 0x1100 && cp <= 0x115F) || (cp >= 0x2E80 && cp <= 0x303E) ||
        (cp >= 0x3040 && cp <= 0xA4CF) || (cp >= 0xAC00 && cp <= 0xD7A3) ||
        (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFE10 && cp <= 0xFE6F) ||
        (cp >= 0xFF00 && cp <= 0xFF60) || (cp >= 0xFFE0 && cp <= 0xFFE6) ||
        (cp >= 0x20000 && cp <= 0x2FFFD) || (cp >= 0x30000 && cp <= 0x3FFFD))
        return 2;
    return 1;
}

static size_t utf8_decode(const char* s, uint32_t* out) {
    unsigned char c = (unsigned char) s[0];
    if (c < 0x80) {
        *out = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        *out = ((uint32_t) (c & 0x1F) << 6) | (uint32_t) (s[1] & 0x3F);
        return 2;
    }
    if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *out = ((uint32_t) (c & 0x0F) << 12) | ((uint32_t) (s[1] & 0x3F) << 6) |
               (uint32_t) (s[2] & 0x3F);
        return 3;
    }
    if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 &&
        (s[3] & 0xC0) == 0x80) {
        *out = ((uint32_t) (c & 0x07) << 18) | ((uint32_t) (s[1] & 0x3F) << 12) |
               ((uint32_t) (s[2] & 0x3F) << 6) | (uint32_t) (s[3] & 0x3F);
        return 4;
    }
    *out = '?';
    return 1;
}

int fm_utf8_width(const char* utf8) {
    int used = 0;
    const char* p = utf8 ? utf8 : "";
    while (*p) {
        uint32_t cp = 0;
        size_t n = utf8_decode(p, &cp);
        used += utf8_char_cols(cp);
        p += n;
    }
    return used;
}

void fm_buf_text_fit(FmBuf* b, const char* utf8, int width) {
    int used = 0;
    const char* p = utf8 ? utf8 : "";
    while (*p && used < width) {
        uint32_t cp = 0;
        size_t n = utf8_decode(p, &cp);
        int cw = utf8_char_cols(cp);
        if (cw == 0) {
            p += n;
            continue;
        }
        if (used + cw > width)
            break;
        if (cp == '?' && (unsigned char) *p >= 0x80)
            fm_buf_append(b, "?", 1);
        else
            fm_buf_append(b, p, n);
        used += cw;
        p += n;
    }
    while (used < width) {
        fm_buf_append(b, " ", 1);
        used++;
    }
}

void fm_buf_flush(FmBuf* b) {
    if (b->len > 0)
        write_all(STDOUT_FILENO, b->data, b->len);
    b->len = 0;
}
