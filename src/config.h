#ifndef DWM_MODERN_FM_CONFIG_H
#define DWM_MODERN_FM_CONFIG_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} FmRgb;

typedef struct {
    char* exts;
    char* open_cmd;
    char* edit_cmd;
} FmRcRule;

typedef struct {
    FmRgb bg_canvas;
    FmRgb bg_bar;
    FmRgb bg_surface;
    FmRgb bg_elevated;
    FmRgb bg_hover;

    FmRgb fg_primary;
    FmRgb fg_secondary;
    FmRgb fg_muted;

    FmRgb accent;
    FmRgb accent_soft;
    FmRgb brand;
    FmRgb success;
    FmRgb warning;
    FmRgb urgent;

    FmRgb border_subtle;
    FmRgb border_strong;
    FmRgb border_focus;

    char theme_name[64];
    char app_terminal[128];
    char app_editor[128];

    FmRcRule* rc_rules;
    size_t rc_count;
    size_t rc_cap;
} FmConfig;

void fm_config_defaults(FmConfig* cfg);
void fm_config_load(FmConfig* cfg);
void fm_config_free(FmConfig* cfg);
const char* fm_config_match_rc(const FmConfig* cfg, const char* filename, int is_edit);

#endif
