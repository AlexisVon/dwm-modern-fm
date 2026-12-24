#ifndef DWM_MODERN_FM_TERM_H
#define DWM_MODERN_FM_TERM_H

#include "config.h"

#include <stddef.h>

typedef enum {
    FM_EV_NONE = 0,
    FM_EV_KEY,
    FM_EV_MOUSE,
    FM_EV_RESIZE
} FmEventType;

typedef enum {
    FM_KEY_UP = 256,
    FM_KEY_DOWN,
    FM_KEY_LEFT,
    FM_KEY_RIGHT,
    FM_KEY_HOME,
    FM_KEY_END,
    FM_KEY_PGUP,
    FM_KEY_PGDN,
    FM_KEY_ESC,
    FM_KEY_ENTER,
    FM_KEY_BACKSPACE,
    FM_KEY_F5
} FmSpecialKey;

typedef enum {
    FM_MOD_SHIFT = 1,
    FM_MOD_ALT = 2,
    FM_MOD_CTRL = 4
} FmModMask;

typedef enum {
    FM_MOUSE_LEFT_PRESS = 1,
    FM_MOUSE_RIGHT_PRESS,
    FM_MOUSE_RELEASE,
    FM_MOUSE_WHEEL_UP,
    FM_MOUSE_WHEEL_DOWN,
    FM_MOUSE_MOVE
} FmMouseAction;

typedef struct {
    FmEventType type;
    int key;
    int mod;
    FmMouseAction mouse;
    int mx;
    int my;
} FmEvent;

typedef struct {
    char* data;
    size_t len;
    size_t cap;
} FmBuf;

void fm_bootstrap_tty(const FmConfig* cfg, int argc, char** argv);
int fm_term_enter(void);
void fm_term_leave(void);
void fm_term_size(int* cols, int* rows);
int fm_term_should_quit(void);
int fm_read_event(FmEvent* ev, int timeout_ms);

void fm_buf_init(FmBuf* b, size_t cap);
void fm_buf_free(FmBuf* b);
void fm_buf_append(FmBuf* b, const char* s, size_t n);
void fm_buf_appendf(FmBuf* b, const char* fmt, ...);
void fm_buf_fg(FmBuf* b, FmRgb c);
void fm_buf_bg(FmBuf* b, FmRgb c);
void fm_buf_reset(FmBuf* b);
void fm_buf_move(FmBuf* b, int row, int col);
int fm_utf8_width(const char* utf8);
void fm_buf_text_fit(FmBuf* b, const char* utf8, int width);
void fm_buf_flush(FmBuf* b);

#endif
