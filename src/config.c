#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char* xstrdup_n(const char* s, size_t n) {
    char* p = malloc(n + 1);
    if (!p)
        return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

static FmRgb rgb_u32(uint32_t v) {
    FmRgb c = {(uint8_t) ((v >> 16) & 0xFFu), (uint8_t) ((v >> 8) & 0xFFu), (uint8_t) (v & 0xFFu)};
    return c;
}

static int parse_hex(const char* s, FmRgb* out) {
    if (!s || !out)
        return -1;
    while (isspace((unsigned char) *s))
        s++;
    if (*s == '#')
        s++;
    if (strlen(s) < 6)
        return -1;
    unsigned int r = 0, g = 0, b = 0;
    if (sscanf(s, "%02x%02x%02x", &r, &g, &b) != 3)
        return -1;
    out->r = (uint8_t) r;
    out->g = (uint8_t) g;
    out->b = (uint8_t) b;
    return 0;
}

static char* trim(char* s) {
    while (isspace((unsigned char) *s))
        s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char) s[len - 1]))
        s[--len] = '\0';
    return s;
}

static void apply_kv(FmConfig* cfg, const char* key, const char* val) {
    if (!key[0] || !val[0])
        return;

    if (strcmp(key, "theme.name") == 0)
        snprintf(cfg->theme_name, sizeof(cfg->theme_name), "%s", val);
    else if (strcmp(key, "app.terminal") == 0)
        snprintf(cfg->app_terminal, sizeof(cfg->app_terminal), "%s", val);
    else if (strcmp(key, "app.editor") == 0)
        snprintf(cfg->app_editor, sizeof(cfg->app_editor), "%s", val);
    else if (strcmp(key, "color.bg.canvas") == 0)
        parse_hex(val, &cfg->bg_canvas);
    else if (strcmp(key, "color.bg.bar") == 0)
        parse_hex(val, &cfg->bg_bar);
    else if (strcmp(key, "color.bg.surface") == 0)
        parse_hex(val, &cfg->bg_surface);
    else if (strcmp(key, "color.bg.elevated") == 0)
        parse_hex(val, &cfg->bg_elevated);
    else if (strcmp(key, "color.bg.hover") == 0)
        parse_hex(val, &cfg->bg_hover);
    else if (strcmp(key, "color.fg.primary") == 0)
        parse_hex(val, &cfg->fg_primary);
    else if (strcmp(key, "color.fg.secondary") == 0)
        parse_hex(val, &cfg->fg_secondary);
    else if (strcmp(key, "color.fg.muted") == 0)
        parse_hex(val, &cfg->fg_muted);
    else if (strcmp(key, "color.accent") == 0)
        parse_hex(val, &cfg->accent);
    else if (strcmp(key, "color.accent.soft") == 0)
        parse_hex(val, &cfg->accent_soft);
    else if (strcmp(key, "color.brand") == 0)
        parse_hex(val, &cfg->brand);
    else if (strcmp(key, "color.success") == 0)
        parse_hex(val, &cfg->success);
    else if (strcmp(key, "color.warning") == 0)
        parse_hex(val, &cfg->warning);
    else if (strcmp(key, "color.urgent") == 0)
        parse_hex(val, &cfg->urgent);
    else if (strcmp(key, "color.border.subtle") == 0)
        parse_hex(val, &cfg->border_subtle);
    else if (strcmp(key, "color.border.strong") == 0)
        parse_hex(val, &cfg->border_strong);
    else if (strcmp(key, "color.border.focus") == 0)
        parse_hex(val, &cfg->border_focus);
}

static void load_file(FmConfig* cfg, const char* path) {
    FILE* fp = fopen(path, "r");
    if (!fp)
        return;
    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        char* p = trim(line);
        if (!p[0] || p[0] == '#')
            continue;
        char* eq = strchr(p, '=');
        if (!eq)
            continue;
        *eq = '\0';
        char* k = trim(p);
        char* v = trim(eq + 1);
        apply_kv(cfg, k, v);
    }
    fclose(fp);
}

static void user_config_dir(char* out, size_t cap) {
    const char* xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        snprintf(out, cap, "%s/dwm-modern", xdg);
        return;
    }
    const char* home = getenv("HOME");
    if (home && home[0]) {
        snprintf(out, cap, "%s/.config/dwm-modern", home);
        return;
    }
    out[0] = '\0';
}

void fm_config_defaults(FmConfig* cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->bg_canvas = rgb_u32(0x1D2021);
    cfg->bg_bar = rgb_u32(0x282828);
    cfg->bg_surface = rgb_u32(0x242424);
    cfg->bg_elevated = rgb_u32(0x32302F);
    cfg->bg_hover = rgb_u32(0x3C3836);

    cfg->fg_primary = rgb_u32(0xEBDBB2);
    cfg->fg_secondary = rgb_u32(0xBDAE93);
    cfg->fg_muted = rgb_u32(0x928374);

    cfg->accent = rgb_u32(0x458588);
    cfg->accent_soft = rgb_u32(0x32484A);
    cfg->brand = rgb_u32(0x83A598);
    cfg->success = rgb_u32(0x98971A);
    cfg->warning = rgb_u32(0xD79921);
    cfg->urgent = rgb_u32(0xCC241D);

    cfg->border_subtle = rgb_u32(0x504945);
    cfg->border_strong = rgb_u32(0x665C54);
    cfg->border_focus = rgb_u32(0x458588);

    snprintf(cfg->theme_name, sizeof(cfg->theme_name), "gruvbox");

    const char* term = getenv("TERMINAL");
    snprintf(cfg->app_terminal, sizeof(cfg->app_terminal), "%s",
             (term && term[0]) ? term : "dwm-st");

    const char* editor = getenv("EDITOR");
    snprintf(cfg->app_editor, sizeof(cfg->app_editor), "%s",
             (editor && editor[0]) ? editor : "nvim");
}

static const char* parse_paren_value(const char* p, char** out) {
    if (*p != '(')
        return NULL;
    p++;
    const char* start = p;
    int depth = 1;
    while (*p && depth > 0) {
        if (*p == '(')
            depth++;
        else if (*p == ')')
            depth--;
        if (depth > 0)
            p++;
    }
    if (depth != 0)
        return NULL;
    size_t len = (size_t) (p - start);
    while (len > 0 && isspace((unsigned char) start[len - 1]))
        len--;
    while (len > 0 && isspace((unsigned char) *start)) {
        start++;
        len--;
    }
    free(*out);
    *out = len > 0 ? xstrdup_n(start, len) : NULL;
    return p + 1;
}

static void load_rc_file(FmConfig* cfg, const char* path) {
    FILE* fp = fopen(path, "r");
    if (!fp)
        return;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char* p = trim(line);
        if (!p[0] || p[0] == '#')
            continue;
        if (*p != '[')
            continue;
        char* rb = strchr(p + 1, ']');
        if (!rb)
            continue;
        *rb = '\0';
        char* exts = trim(p + 1);
        if (!exts[0])
            continue;

        char* open_cmd = NULL;
        char* edit_cmd = NULL;
        const char* cur = rb + 1;
        while (*cur) {
            while (isspace((unsigned char) *cur))
                cur++;
            if (!*cur)
                break;
            if (strncmp(cur, "<open>", 6) == 0) {
                cur = parse_paren_value(cur + 6, &open_cmd);
                if (!cur)
                    break;
            } else if (strncmp(cur, "<edit>", 6) == 0) {
                cur = parse_paren_value(cur + 6, &edit_cmd);
                if (!cur)
                    break;
            } else {
                break;
            }
        }
        if (!open_cmd && !edit_cmd) {
            free(open_cmd);
            free(edit_cmd);
            continue;
        }
        if (cfg->rc_count == cfg->rc_cap) {
            size_t ncap = cfg->rc_cap ? cfg->rc_cap * 2 : 16;
            FmRcRule* nr = realloc(cfg->rc_rules, ncap * sizeof(FmRcRule));
            if (!nr) {
                free(open_cmd);
                free(edit_cmd);
                break;
            }
            cfg->rc_rules = nr;
            cfg->rc_cap = ncap;
        }
        char* dup_exts = xstrdup_n(exts, strlen(exts));
        if (!dup_exts) {
            free(open_cmd);
            free(edit_cmd);
            break;
        }
        cfg->rc_rules[cfg->rc_count].exts = dup_exts;
        cfg->rc_rules[cfg->rc_count].open_cmd = open_cmd;
        cfg->rc_rules[cfg->rc_count].edit_cmd = edit_cmd;
        cfg->rc_count++;
    }
    fclose(fp);
}

static int ext_list_matches(const char* exts, const char* target) {
    const char* p = exts;
    while (*p) {
        while (*p && (isspace((unsigned char) *p) || *p == ','))
            p++;
        const char* start = p;
        while (*p && *p != ',')
            p++;
        const char* end = p;
        while (end > start && isspace((unsigned char) end[-1]))
            end--;
        if (start < end && *start == '.')
            start++;
        size_t len = (size_t) (end - start);
        if (len == strlen(target) && strncasecmp(start, target, len) == 0)
            return 1;
    }
    return 0;
}

void fm_config_load(FmConfig* cfg) {
    fm_config_defaults(cfg);

    char udir[256], uconf[320], tpath[384];
    user_config_dir(udir, sizeof(udir));
    if (udir[0])
        snprintf(uconf, sizeof(uconf), "%s/dwm-modern.conf", udir);
    else
        uconf[0] = '\0';

    load_file(cfg, "/usr/share/dwm-modern/dwm-modern.conf");
    load_file(cfg, "/usr/local/share/dwm-modern/dwm-modern.conf");
    if (uconf[0])
        load_file(cfg, uconf);

    char theme[64];
    snprintf(theme, sizeof(theme), "%s", cfg->theme_name[0] ? cfg->theme_name : "gruvbox");

    snprintf(tpath, sizeof(tpath), "/usr/share/dwm-modern/themes/%s.theme", theme);
    load_file(cfg, tpath);
    snprintf(tpath, sizeof(tpath), "/usr/local/share/dwm-modern/themes/%s.theme", theme);
    load_file(cfg, tpath);
    if (udir[0]) {
        snprintf(tpath, sizeof(tpath), "%s/themes/%s.theme", udir, theme);
        load_file(cfg, tpath);
    }

    if (uconf[0])
        load_file(cfg, uconf);

    const char* home = getenv("HOME");
    if (home && home[0]) {
        char rcpath[384];
        snprintf(rcpath, sizeof(rcpath), "%s/.dwmfmrc", home);
        load_rc_file(cfg, rcpath);
    }
}

void fm_config_free(FmConfig* cfg) {
    if (!cfg)
        return;
    for (size_t i = 0; i < cfg->rc_count; i++) {
        free(cfg->rc_rules[i].exts);
        free(cfg->rc_rules[i].open_cmd);
        free(cfg->rc_rules[i].edit_cmd);
    }
    free(cfg->rc_rules);
    cfg->rc_rules = NULL;
    cfg->rc_count = 0;
    cfg->rc_cap = 0;
}

const char* fm_config_match_rc(const FmConfig* cfg, const char* filename, int is_edit) {
    if (!cfg || !filename || !filename[0])
        return NULL;

    const char* dot = strrchr(filename, '.');
    const char* ext = (dot && dot != filename && dot[1] != '\0') ? dot + 1 : "";

    if (ext[0]) {
        for (size_t i = 0; i < cfg->rc_count; i++) {
            const char* cmd = is_edit ? cfg->rc_rules[i].edit_cmd : cfg->rc_rules[i].open_cmd;
            if (cmd && cmd[0] && ext_list_matches(cfg->rc_rules[i].exts, ext))
                return cmd;
        }
    }
    for (size_t i = 0; i < cfg->rc_count; i++) {
        const char* cmd = is_edit ? cfg->rc_rules[i].edit_cmd : cfg->rc_rules[i].open_cmd;
        if (cmd && cmd[0] && ext_list_matches(cfg->rc_rules[i].exts, "*"))
            return cmd;
    }
    return NULL;
}
