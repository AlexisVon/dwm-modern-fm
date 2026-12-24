#include "config.h"
#include "fs.h"
#include "term.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_CRUMBS 32
#define MAX_PREVIEW_LINES 128
#define MENU_WIDTH 18

typedef struct {
    int x0;
    int x1;
    char path[PATH_MAX];
} Crumb;

typedef struct {
    int x;
    int y;
    int w;
    int h;
} FmRect;

typedef enum {
    LAYOUT_TOO_SMALL = 0,
    LAYOUT_WIDE_3COL,
    LAYOUT_WIDE_2COL,
    LAYOUT_TALL_2ROW,
    LAYOUT_NO_PREVIEW
} LayoutMode;

typedef struct {
    FmConfig cfg;
    char cwd[PATH_MAX];
    char parent_dir[PATH_MAX];
    FmDir parent;
    FmDir cur;
    int sel;
    int scroll;
    int parent_preview_idx;
    int show_hidden;
    char filter[128];
    int filtering;

    char* prev_lines[MAX_PREVIEW_LINES];
    int prev_count;
    int prev_is_binary;
    int prev_is_dir;
    FmDir prev_dir;
    int prev_scroll;
    char prev_path[PATH_MAX];

    int cols;
    int rows;
    LayoutMode layout;
    FmRect parent_rect;
    FmRect cur_rect;
    FmRect preview_rect;
    int hdiv_y;

    Crumb crumbs[MAX_CRUMBS];
    int ncrumbs;

    int menu_open;
    int menu_x;
    int menu_y;
    int menu_sel;

    int last_click_row;
    struct timespec last_click_ts;
    int last_parent_click_row;
    struct timespec last_parent_click_ts;
    int dragging_scrollbar;
    struct timespec last_wheel_ts;
    int last_wheel_dir;
    int wheel_streak;
    char status[256];
    FmBuf buf;
    int running;
} App;

static const char* MENU_ITEMS[] = {
    "Open",
    "Edit",
    "Refresh",
    "Hidden?",
    "Home",
    "Quit",
};
static const int MENU_COUNT = (int) (sizeof(MENU_ITEMS) / sizeof(MENU_ITEMS[0]));

static long timespec_diff_ms(struct timespec a, struct timespec b) {
    return (a.tv_sec - b.tv_sec) * 1000L + (a.tv_nsec - b.tv_nsec) / 1000000L;
}

static void parent_of(const char* path, char* out, size_t cap) {
    if (!path || strcmp(path, "/") == 0) {
        snprintf(out, cap, "/");
        return;
    }
    snprintf(out, cap, "%s", path);
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/')
        out[--len] = '\0';
    char* slash = strrchr(out, '/');
    if (!slash || slash == out)
        snprintf(out, cap, "/");
    else
        *slash = '\0';
}

static const char* base_of(const char* path) {
    if (strcmp(path, "/") == 0)
        return "/";
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void clear_preview(App* app) {
    fm_preview_free(app->prev_lines, app->prev_count);
    app->prev_count = 0;
    app->prev_is_binary = 0;
    app->prev_is_dir = 0;
    fm_dir_free(&app->prev_dir);
    app->prev_scroll = 0;
    app->prev_path[0] = '\0';
}

static const FmEntry* active_entry(const App* app, char* out_path, size_t cap) {
    const FmEntry* e = NULL;
    const char* dir = NULL;
    if (app->parent_preview_idx >= 0 && (size_t) app->parent_preview_idx < app->parent.count) {
        e = &app->parent.items[app->parent_preview_idx];
        dir = app->parent_dir;
    } else if (app->cur.count > 0 && app->sel >= 0 && (size_t) app->sel < app->cur.count) {
        e = &app->cur.items[app->sel];
        dir = app->cwd;
    } else {
        return NULL;
    }
    if (out_path && cap > 0) {
        if (strcmp(dir, "/") == 0) {
            if (snprintf(out_path, cap, "/%s", e->name) >= (int) cap)
                return NULL;
        } else if (snprintf(out_path, cap, "%s/%s", dir, e->name) >= (int) cap) {
            return NULL;
        }
    }
    return e;
}

static void update_preview(App* app) {
    char full[PATH_MAX];
    const FmEntry* e = active_entry(app, full, sizeof(full));
    if (!e) {
        clear_preview(app);
        return;
    }

    if (strcmp(full, app->prev_path) == 0)
        return;

    clear_preview(app);
    snprintf(app->prev_path, sizeof(app->prev_path), "%s", full);

    if (e->is_dir) {
        app->prev_is_dir = 1;
        fm_dir_load(&app->prev_dir, full, app->show_hidden, NULL);
    } else if (e->size > 2 * 1024 * 1024) {
        app->prev_is_binary = 1;
    } else {
        int n = fm_preview_file(full, app->prev_lines, MAX_PREVIEW_LINES, 256, &app->prev_is_binary);
        if (n < 0)
            app->prev_is_binary = 1;
        else
            app->prev_count = n;
    }
}

static void reload_dirs(App* app, const char* select_name) {
    app->parent_preview_idx = -1;
    parent_of(app->cwd, app->parent_dir, sizeof(app->parent_dir));
    if (strcmp(app->cwd, "/") != 0)
        fm_dir_load(&app->parent, app->parent_dir, app->show_hidden, NULL);
    else
        fm_dir_free(&app->parent);

    fm_dir_load(&app->cur, app->cwd, app->show_hidden, app->filter);
    if (app->cur.err)
        snprintf(app->status, sizeof(app->status), "Error: %s", strerror(app->cur.err));
    else
        app->status[0] = '\0';

    if (select_name && select_name[0]) {
        int idx = fm_dir_find_index(&app->cur, select_name);
        app->sel = idx >= 0 ? idx : 0;
    } else if (app->cur.count == 0) {
        app->sel = 0;
    } else if ((size_t) app->sel >= app->cur.count) {
        app->sel = (int) app->cur.count - 1;
    }
    app->prev_path[0] = '\0';
    update_preview(app);
}

static void refresh_current(App* app, const char* status_msg) {
    char old_sel_name[PATH_MAX] = "";
    int old_rel_row = app->sel - app->scroll;
    int old_scroll = app->scroll;
    if (app->cur.count > 0 && app->sel >= 0 && (size_t) app->sel < app->cur.count)
        snprintf(old_sel_name, sizeof(old_sel_name), "%s", app->cur.items[app->sel].name);

    char old_parent_preview_name[PATH_MAX] = "";
    if (app->parent_preview_idx >= 0 && (size_t) app->parent_preview_idx < app->parent.count)
        snprintf(old_parent_preview_name, sizeof(old_parent_preview_name), "%s",
                 app->parent.items[app->parent_preview_idx].name);

    char old_prev_path[PATH_MAX] = "";
    int old_prev_scroll = app->prev_scroll;
    snprintf(old_prev_path, sizeof(old_prev_path), "%s", app->prev_path);

    parent_of(app->cwd, app->parent_dir, sizeof(app->parent_dir));
    if (strcmp(app->cwd, "/") != 0)
        fm_dir_load(&app->parent, app->parent_dir, app->show_hidden, NULL);
    else
        fm_dir_free(&app->parent);

    fm_dir_load(&app->cur, app->cwd, app->show_hidden, app->filter);

    if (old_sel_name[0]) {
        int idx = fm_dir_find_index(&app->cur, old_sel_name);
        if (idx >= 0) {
            app->sel = idx;
            app->scroll = idx - old_rel_row;
        } else if (app->cur.count == 0) {
            app->sel = 0;
            app->scroll = 0;
        } else {
            if (app->sel >= (int) app->cur.count)
                app->sel = (int) app->cur.count - 1;
            if (app->sel < 0)
                app->sel = 0;
            app->scroll = old_scroll;
        }
    } else {
        app->sel = 0;
        app->scroll = 0;
    }

    if (old_parent_preview_name[0])
        app->parent_preview_idx = fm_dir_find_index(&app->parent, old_parent_preview_name);
    else
        app->parent_preview_idx = -1;

    app->prev_path[0] = '\0';
    update_preview(app);
    if (old_prev_path[0] && strcmp(old_prev_path, app->prev_path) == 0)
        app->prev_scroll = old_prev_scroll;

    if (app->cur.err)
        snprintf(app->status, sizeof(app->status), "Error: %s", strerror(app->cur.err));
    else if (status_msg && status_msg[0])
        snprintf(app->status, sizeof(app->status), "%s", status_msg);
    else
        app->status[0] = '\0';
}

static void chdir_to(App* app, const char* target, const char* select_name) {
    char resolved[PATH_MAX];
    if (!realpath(target, resolved)) {
        snprintf(app->status, sizeof(app->status), "Cannot open: %s", strerror(errno));
        return;
    }
    snprintf(app->cwd, sizeof(app->cwd), "%s", resolved);
    app->parent_preview_idx = -1;
    app->dragging_scrollbar = 0;
    app->filter[0] = '\0';
    app->filtering = 0;
    app->sel = 0;
    app->scroll = 0;
    reload_dirs(app, select_name);
}

static int rect_contains(FmRect r, int x, int y) {
    return r.w > 0 && r.h > 0 && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

static void compute_layout(App* app) {
    fm_term_size(&app->cols, &app->rows);
    int w = app->cols;
    int h = app->rows;
    app->parent_rect = (FmRect){0, 0, 0, 0};
    app->cur_rect = (FmRect){0, 0, 0, 0};
    app->preview_rect = (FmRect){0, 0, 0, 0};
    app->hdiv_y = -1;

    if (w < 24 || h < 9) {
        app->layout = LAYOUT_TOO_SMALL;
        return;
    }

    int body_y = 2;
    int body_h = h - 3;
    int is_wide = (w >= h * 2);

    if (is_wide && w >= 78) {
        int pw = (w * 16) / 100;
        if (pw < 16)
            pw = 16;
        if (pw > 26)
            pw = 26;
        int avail = w - pw - 2;
        int cw = (avail * 48) / 100;
        if (cw < 26)
            cw = 26;
        if (cw > 72)
            cw = 72;
        int rx = pw + 1 + cw + 1;
        int rw = w - rx;
        app->layout = LAYOUT_WIDE_3COL;
        app->parent_rect = (FmRect){0, body_y, pw, body_h};
        app->cur_rect = (FmRect){pw + 1, body_y, cw, body_h};
        app->preview_rect = (FmRect){rx, body_y, rw, body_h};
    } else if (is_wide && w >= 52) {
        int cw = w / 2;
        if (cw > 64)
            cw = 64;
        int rx = cw + 1;
        app->layout = LAYOUT_WIDE_2COL;
        app->cur_rect = (FmRect){0, body_y, cw, body_h};
        app->preview_rect = (FmRect){rx, body_y, w - rx, body_h};
    } else if (!is_wide && h >= 16) {
        int top_h = (body_h * 50) / 100;
        if (top_h < 4)
            top_h = 4;
        int bot_h = body_h - top_h - 2;
        app->layout = LAYOUT_TALL_2ROW;
        app->hdiv_y = body_y + top_h;
        if (w >= 40) {
            int pw = (w * 30) / 100;
            if (pw < 12)
                pw = 12;
            if (pw > 22)
                pw = 22;
            app->parent_rect = (FmRect){0, body_y, pw, top_h};
            app->cur_rect = (FmRect){pw + 1, body_y, w - pw - 1, top_h};
        } else {
            app->cur_rect = (FmRect){0, body_y, w, top_h};
        }
        app->preview_rect = (FmRect){0, app->hdiv_y + 2, w, bot_h};
    } else {
        app->layout = LAYOUT_NO_PREVIEW;
        if (w >= 40) {
            int pw = (w * 30) / 100;
            if (pw < 12)
                pw = 12;
            if (pw > 22)
                pw = 22;
            app->parent_rect = (FmRect){0, body_y, pw, body_h};
            app->cur_rect = (FmRect){pw + 1, body_y, w - pw - 1, body_h};
        } else {
            app->cur_rect = (FmRect){0, body_y, w, body_h};
        }
    }
}

static void ensure_scroll(App* app) {
    int list_h = app->cur_rect.h;
    if (list_h < 1)
        list_h = 1;
    if (app->sel < app->scroll)
        app->scroll = app->sel;
    if (app->sel >= app->scroll + list_h)
        app->scroll = app->sel - list_h + 1;
    int max_scroll = (int) app->cur.count - list_h;
    if (max_scroll < 0)
        max_scroll = 0;
    if (app->scroll > max_scroll)
        app->scroll = max_scroll;
    if (app->scroll < 0)
        app->scroll = 0;

    int prev_total = app->prev_is_dir ? (int) app->prev_dir.count : app->prev_count;
    int prev_h = app->preview_rect.h > 0 ? app->preview_rect.h : 1;
    int max_prev_scroll = prev_total - prev_h;
    if (max_prev_scroll < 0)
        max_prev_scroll = 0;
    if (app->prev_scroll > max_prev_scroll)
        app->prev_scroll = max_prev_scroll;
    if (app->prev_scroll < 0)
        app->prev_scroll = 0;
}

static int compute_parent_scroll(const App* app, int parent_sel) {
    int ph = app->parent_rect.h;
    if (ph <= 0)
        return 0;
    int ps = (parent_sel >= ph) ? parent_sel - ph / 2 : 0;
    int max_ps = (int) app->parent.count - ph;
    if (max_ps < 0)
        max_ps = 0;
    if (ps > max_ps)
        ps = max_ps;
    if (ps < 0)
        ps = 0;
    return ps;
}

static int has_cur_scrollbar(const App* app) {
    if (app->parent_preview_idx >= 0 && (size_t) app->parent_preview_idx < app->parent.count)
        return 0;
    return (int) app->cur.count > app->cur_rect.h && app->cur_rect.h >= 2 && app->cur_rect.w >= 12;
}

static void calc_scrollbar(int total, int view_h, int scroll, int* thumb_y, int* thumb_h) {
    if (total <= view_h || view_h <= 0) {
        *thumb_y = 0;
        *thumb_h = view_h;
        return;
    }
    int th = (view_h * view_h) / total;
    if (th < 1)
        th = 1;
    if (th > view_h)
        th = view_h;
    int max_scroll = total - view_h;
    int track = view_h - th;
    int ty = (max_scroll > 0 && track > 0) ? (int) (((long long) scroll * track) / max_scroll) : 0;
    if (ty < 0)
        ty = 0;
    if (ty > track)
        ty = track;
    *thumb_y = ty;
    *thumb_h = th;
}

static void scroll_to_scrollbar_y(App* app, int my) {
    int vh = app->cur_rect.h;
    int total = (int) app->cur.count;
    if (vh <= 1 || total <= vh)
        return;
    int rel_y = my - app->cur_rect.y;
    if (rel_y < 0)
        rel_y = 0;
    if (rel_y >= vh)
        rel_y = vh - 1;
    int max_scroll = total - vh;
    int rel_sel = app->sel - app->scroll;
    if (rel_sel < 0)
        rel_sel = 0;
    if (rel_sel >= vh)
        rel_sel = vh - 1;
    int new_scroll = (int) (((long long) rel_y * max_scroll) / (vh - 1));
    app->scroll = new_scroll;
    app->sel = new_scroll + rel_sel;
    if (app->sel >= total)
        app->sel = total - 1;
    if (app->sel < 0)
        app->sel = 0;
    app->parent_preview_idx = -1;
    update_preview(app);
}

static int wheel_step(App* app, int dir, int mod, int page_h) {
    if (page_h < 1)
        page_h = 1;
    if (mod & (FM_MOD_SHIFT | FM_MOD_CTRL))
        return page_h > 1 ? page_h - 1 : 1;

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    long diff = timespec_diff_ms(now, app->last_wheel_ts);
    if (dir == app->last_wheel_dir && diff >= 0 && diff < 70) {
        if (app->wheel_streak < 20)
            app->wheel_streak++;
    } else {
        app->wheel_streak = 0;
    }
    app->last_wheel_ts = now;
    app->last_wheel_dir = dir;

    if (app->wheel_streak >= 10)
        return page_h > 24 ? page_h : 24;
    if (app->wheel_streak >= 6)
        return 24;
    if (app->wheel_streak >= 3)
        return 9;
    return 3;
}

static void run_shell_detached(const char* cmd_tpl, const char* path) {
    char qpath[PATH_MAX * 2];
    size_t qi = 0;
    qpath[qi++] = '\'';
    for (const char* p = path; *p && qi + 5 < sizeof(qpath); p++) {
        if (*p == '\'') {
            memcpy(qpath + qi, "'\\''", 4);
            qi += 4;
        } else {
            qpath[qi++] = *p;
        }
    }
    qpath[qi++] = '\'';
    qpath[qi] = '\0';

    size_t cap = strlen(cmd_tpl) + qi + 64;
    char* expanded = malloc(cap);
    if (!expanded)
        return;
    size_t oi = 0;
    int replaced = 0;
    const char* s = cmd_tpl;
    while (*s) {
        if (strncmp(s, "%path%", 6) == 0) {
            if (oi + qi + 1 >= cap) {
                cap = (cap + qi + 64) * 2;
                char* tmp = realloc(expanded, cap);
                if (!tmp) {
                    free(expanded);
                    return;
                }
                expanded = tmp;
            }
            memcpy(expanded + oi, qpath, qi);
            oi += qi;
            s += 6;
            replaced = 1;
        } else {
            if (oi + 2 >= cap) {
                cap *= 2;
                char* tmp = realloc(expanded, cap);
                if (!tmp) {
                    free(expanded);
                    return;
                }
                expanded = tmp;
            }
            expanded[oi++] = *s++;
        }
    }
    if (!replaced) {
        if (oi + qi + 2 >= cap) {
            cap += qi + 16;
            char* tmp = realloc(expanded, cap);
            if (!tmp) {
                free(expanded);
                return;
            }
            expanded = tmp;
        }
        expanded[oi++] = ' ';
        memcpy(expanded + oi, qpath, qi);
        oi += qi;
    }
    expanded[oi] = '\0';

    pid_t pid = fork();
    if (pid == 0) {
        pid_t gpid = fork();
        if (gpid == 0) {
            setsid();
            freopen("/dev/null", "r", stdin);
            freopen("/dev/null", "w", stdout);
            freopen("/dev/null", "w", stderr);
            execl("/bin/sh", "sh", "-c", expanded, (char*) NULL);
            _exit(127);
        }
        _exit(gpid < 0 ? 1 : 0);
    } else if (pid > 0) {
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR);
    }
    free(expanded);
}

static void open_with_editor(App* app, const char* path) {
    const char* term = app->cfg.app_terminal[0] ? app->cfg.app_terminal : "dwm-st";
    const char* editor = app->cfg.app_editor[0] ? app->cfg.app_editor : "nvim";
    pid_t pid = fork();
    if (pid == 0) {
        pid_t gpid = fork();
        if (gpid == 0) {
            setsid();
            freopen("/dev/null", "r", stdin);
            freopen("/dev/null", "w", stdout);
            freopen("/dev/null", "w", stderr);
            execlp(term, term, "-e", editor, path, (char*) NULL);
            _exit(127);
        }
        _exit(gpid < 0 ? 1 : 0);
    } else if (pid > 0) {
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR);
    }
}

static void open_detached(const char* path) {
    pid_t pid = fork();
    if (pid == 0) {
        pid_t gpid = fork();
        if (gpid == 0) {
            setsid();
            freopen("/dev/null", "r", stdin);
            freopen("/dev/null", "w", stdout);
            freopen("/dev/null", "w", stderr);
            execlp("xdg-open", "xdg-open", path, (char*) NULL);
            _exit(127);
        }
        _exit(gpid < 0 ? 1 : 0);
    } else if (pid > 0) {
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR);
    }
}

static void activate_selected(App* app, int force_edit) {
    char full[PATH_MAX];
    const FmEntry* e = active_entry(app, full, sizeof(full));
    if (!e)
        return;

    if (e->is_dir) {
        chdir_to(app, full, NULL);
        return;
    }
    const char* rc = fm_config_match_rc(&app->cfg, e->name, force_edit);
    if (rc) {
        run_shell_detached(rc, full);
        snprintf(app->status, sizeof(app->status), "%s: %s", force_edit ? "Edit" : "Open",
                 e->name);
    } else if (force_edit) {
        open_with_editor(app, full);
        snprintf(app->status, sizeof(app->status), "Edit: %s", e->name);
    } else {
        open_detached(full);
        snprintf(app->status, sizeof(app->status), "Opened: %s", e->name);
    }
}

static void resolve_action_label(const App* app, const FmEntry* e, int is_edit, char* out,
                                 size_t cap) {
    if (!e || cap == 0)
        return;
    if (e->is_dir) {
        snprintf(out, cap, "enter");
        return;
    }
    const char* rc = fm_config_match_rc(&app->cfg, e->name, is_edit);
    const char* src = rc ? rc : (is_edit ? app->cfg.app_editor : "xdg-open");
    if (!src || !src[0])
        src = is_edit ? "nvim" : "xdg-open";

    while (*src == ' ' || *src == '\t')
        src++;
    const char* end = src;
    while (*end && *end != ' ' && *end != '\t')
        end++;
    const char* slash = end;
    while (slash > src && slash[-1] != '/')
        slash--;
    size_t len = (size_t) (end - slash);
    if (len >= cap)
        len = cap - 1;
    memcpy(out, slash, len);
    out[len] = '\0';
}

static void preview_summary(const App* app, char* out, size_t cap) {
    const FmEntry* ae = active_entry(app, NULL, 0);
    if (!ae) {
        out[0] = '\0';
        return;
    }
    if (app->prev_is_dir) {
        snprintf(out, cap, "%zu items", app->prev_dir.count);
    } else if (app->prev_is_binary) {
        snprintf(out, cap, "INFO");
    } else {
        char sz[24];
        fm_format_size(ae->size, sz, sizeof(sz));
        snprintf(out, cap, "%dL · %s", app->prev_count, sz);
    }
}

static void draw_header(App* app, FmBuf* b) {
    fm_buf_move(b, 0, 0);
    fm_buf_bg(b, app->cfg.bg_bar);
    fm_buf_fg(b, app->cfg.fg_primary);
    app->ncrumbs = 0;

    char badges[160] = "";
    size_t blen = 0;
    if (app->show_hidden)
        blen += (size_t) snprintf(badges + blen, sizeof(badges) - blen, "[.hidden] ");
    if (app->filter[0])
        blen += (size_t) snprintf(badges + blen, sizeof(badges) - blen, "[/%s] ", app->filter);
    snprintf(badges + blen, sizeof(badges) - blen, "%zu items ", app->cur.count);
    int badge_w = fm_utf8_width(badges);
    if (badge_w > app->cols / 2)
        badge_w = 0;
    int max_crumb_col = app->cols - badge_w - 1;

    int col = 1;
    fm_buf_append(b, " ", 1);

    /* Root crumb */
    if (app->ncrumbs < MAX_CRUMBS && col <= max_crumb_col) {
        Crumb* c = &app->crumbs[app->ncrumbs++];
        c->x0 = col;
        c->x1 = col;
        snprintf(c->path, sizeof(c->path), "/");
    }
    fm_buf_fg(b, app->cfg.brand);
    fm_buf_append(b, "/", 1);
    col++;

    if (strcmp(app->cwd, "/") != 0) {
        char tmp[PATH_MAX];
        char acc[PATH_MAX] = "";
        snprintf(tmp, sizeof(tmp), "%s", app->cwd + 1);
        char* save = NULL;
        for (char* tok = strtok_r(tmp, "/", &save); tok && col < max_crumb_col;
             tok = strtok_r(NULL, "/", &save)) {
            if (col > 2) {
                fm_buf_fg(b, app->cfg.fg_muted);
                fm_buf_append(b, "/", 1);
                col++;
            }
            size_t alen = strlen(acc);
            snprintf(acc + alen, sizeof(acc) - alen, "/%s", tok);
            int avail = max_crumb_col - col;
            int tlen = fm_utf8_width(tok);
            int draw_w = tlen < avail ? tlen : avail;
            if (draw_w <= 0)
                break;

            int is_last = (strcmp(acc, app->cwd) == 0);
            fm_buf_fg(b, is_last ? app->cfg.fg_primary : app->cfg.fg_secondary);
            fm_buf_text_fit(b, tok, draw_w);
            if (app->ncrumbs < MAX_CRUMBS) {
                Crumb* c = &app->crumbs[app->ncrumbs++];
                c->x0 = col;
                c->x1 = col + draw_w - 1;
                snprintf(c->path, sizeof(c->path), "%s", acc);
            }
            col += draw_w;
        }
    }

    int pad_to = badge_w > 0 ? app->cols - badge_w : app->cols;
    while (col < pad_to) {
        fm_buf_append(b, " ", 1);
        col++;
    }
    if (badge_w > 0) {
        fm_buf_fg(b, app->show_hidden || app->filter[0] ? app->cfg.warning : app->cfg.fg_muted);
        fm_buf_text_fit(b, badges, badge_w);
    }
}

static void draw_preview_header(App* app, FmBuf* b, int y, int x, int w) {
    fm_buf_move(b, y, x);
    fm_buf_bg(b, app->cfg.bg_elevated);
    const FmEntry* ae = active_entry(app, NULL, 0);
    char left[160];
    char right[64] = "";
    if (ae) {
        snprintf(left, sizeof(left), " PREVIEW · %s", ae->name);
        preview_summary(app, right, sizeof(right));
    } else {
        snprintf(left, sizeof(left), " PREVIEW");
    }
    int rlen = fm_utf8_width(right);
    int rw = rlen > 0 ? rlen + 1 : 0;
    int lw = w - rw;
    if (lw < 8) {
        rw = 0;
        lw = w;
    }
    fm_buf_fg(b, app->cfg.brand);
    fm_buf_text_fit(b, left, lw);
    if (rw > 0) {
        fm_buf_fg(b, app->cfg.fg_muted);
        fm_buf_appendf(b, "%s ", right);
    }
}

static void draw_panel_headers(App* app, FmBuf* b) {
    int previewing_parent = (app->parent_preview_idx >= 0 &&
                             (size_t) app->parent_preview_idx < app->parent.count);
    fm_buf_move(b, 1, 0);
    fm_buf_bg(b, app->cfg.bg_elevated);
    fm_buf_text_fit(b, "", app->cols);

    if (app->parent_rect.w > 0) {
        char plabel[64];
        snprintf(plabel, sizeof(plabel), " PARENT · %zu", app->parent.count);
        fm_buf_move(b, 1, app->parent_rect.x);
        fm_buf_fg(b, previewing_parent ? app->cfg.accent : app->cfg.fg_muted);
        fm_buf_text_fit(b, plabel, app->parent_rect.w);

        fm_buf_move(b, 1, app->cur_rect.x - 1);
        fm_buf_fg(b, app->cfg.border_subtle);
        fm_buf_append(b, "│", strlen("│"));
    }

    {
        int cw = has_cur_scrollbar(app) ? app->cur_rect.w - 1 : app->cur_rect.w;
        int show_sz = (cw >= 26);
        int show_mtime = (cw >= 46);
        int show_perm = (cw >= 62);
        char right[64] = "";
        size_t rl = 0;
        if (show_mtime)
            rl += (size_t) snprintf(right + rl, sizeof(right) - rl, "%-11s  ", "MODIFIED");
        if (show_perm)
            rl += (size_t) snprintf(right + rl, sizeof(right) - rl, "%-10s  ", "PERM");
        if (show_sz)
            snprintf(right + rl, sizeof(right) - rl, "%8s ", "SIZE");
        int rw = (int) strlen(right);
        int lw = cw - rw;
        if (lw < 4) {
            rw = 0;
            lw = cw;
        }
        fm_buf_move(b, 1, app->cur_rect.x);
        fm_buf_fg(b, previewing_parent ? app->cfg.fg_muted : app->cfg.accent);
        fm_buf_text_fit(b, previewing_parent ? " (parent preview)" : " NAME", lw);
        if (rw > 0) {
            fm_buf_fg(b, app->cfg.fg_muted);
            fm_buf_append(b, right, (size_t) rw);
        }
    }

    if (app->preview_rect.w > 0 && app->hdiv_y < 0) {
        fm_buf_move(b, 1, app->preview_rect.x - 1);
        fm_buf_fg(b, app->cfg.border_subtle);
        fm_buf_append(b, "│", strlen("│"));
        draw_preview_header(app, b, 1, app->preview_rect.x, app->preview_rect.w);
    }
}

static FmRgb entry_fg(const App* app, const FmEntry* e) {
    if (e->is_dir)
        return app->cfg.brand;
    if (e->is_link)
        return app->cfg.accent;
    if (e->is_exec)
        return app->cfg.success;
    return app->cfg.fg_primary;
}

static void draw_row(App* app, FmBuf* b, int row, int col, int width, const FmEntry* e,
                     int selected, int show_size, int focused) {
    fm_buf_move(b, row, col);
    if (!e) {
        fm_buf_bg(b, app->cfg.bg_canvas);
        fm_buf_text_fit(b, "", width);
        return;
    }

    FmRgb row_bg = selected ? (focused ? app->cfg.accent_soft : app->cfg.bg_elevated)
                            : app->cfg.bg_canvas;
    fm_buf_bg(b, row_bg);

    int show_sz = (show_size && width >= 26);
    int show_mtime = (show_size && width >= 46);
    int show_perm = (show_size && width >= 62);

    int right_w = 0;
    if (show_mtime)
        right_w += 13;
    if (show_perm)
        right_w += 12;
    if (show_sz)
        right_w += 9;

    int prefix_w = 3; /* focus bar (1) + dir arrow/pad (2) */
    int name_w = width - prefix_w - right_w;
    if (name_w < 4) {
        right_w = 0;
        show_sz = show_mtime = show_perm = 0;
        name_w = width - prefix_w;
        if (name_w < 1)
            name_w = 1;
    }

    if (selected && focused) {
        fm_buf_fg(b, app->cfg.accent);
        fm_buf_append(b, "▌", strlen("▌"));
    } else {
        fm_buf_append(b, " ", 1);
    }

    fm_buf_fg(b, selected ? app->cfg.fg_primary : entry_fg(app, e));
    if (e->is_dir)
        fm_buf_append(b, "▸ ", strlen("▸ "));
    else
        fm_buf_append(b, "  ", 2);

    char label[PATH_MAX + 4];
    snprintf(label, sizeof(label), "%s%s", e->name, e->is_dir ? "/" : (e->is_link ? "@" : ""));
    fm_buf_text_fit(b, label, name_w);

    if (show_mtime) {
        struct tm tm_buf;
        char tbuf[16] = "-- -- --:--";
        if (localtime_r(&e->mtime, &tm_buf))
            strftime(tbuf, sizeof(tbuf), "%m-%d %H:%M", &tm_buf);
        fm_buf_fg(b, selected ? app->cfg.fg_secondary : app->cfg.fg_muted);
        fm_buf_appendf(b, "%-11s  ", tbuf);
    }
    if (show_perm) {
        char mode[16];
        fm_format_mode(e->mode, mode, sizeof(mode));
        fm_buf_fg(b, selected ? app->cfg.fg_secondary : app->cfg.fg_muted);
        fm_buf_appendf(b, "%-10s  ", mode);
    }
    if (show_sz) {
        char sz[24];
        if (e->is_dir)
            snprintf(sz, sizeof(sz), "<DIR>");
        else
            fm_format_size(e->size, sz, sizeof(sz));
        fm_buf_fg(b, selected ? app->cfg.fg_secondary : app->cfg.fg_muted);
        fm_buf_appendf(b, "%8s ", sz);
    }
}

static void draw_preview_row(App* app, FmBuf* b, int row, int line_idx) {
    int rx = app->preview_rect.x;
    int rw = app->preview_rect.w;
    fm_buf_move(b, row, rx);
    fm_buf_bg(b, app->cfg.bg_surface);
    if (!active_entry(app, NULL, 0)) {
        fm_buf_fg(b, app->cfg.fg_muted);
        fm_buf_text_fit(b, line_idx == 0 ? " (empty)" : "", rw);
        return;
    }

    if (app->prev_is_dir) {
        int idx = line_idx + app->prev_scroll;
        if (idx >= 0 && (size_t) idx < app->prev_dir.count) {
            const FmEntry* e = &app->prev_dir.items[idx];
            int show_sz = (rw >= 26);
            int sz_w = show_sz ? 9 : 0;
            int name_w = rw - 3 - sz_w;
            if (name_w < 1)
                name_w = 1;
            fm_buf_fg(b, entry_fg(app, e));
            if (e->is_dir)
                fm_buf_append(b, " ▸ ", strlen(" ▸ "));
            else
                fm_buf_append(b, "   ", 3);
            char label[PATH_MAX + 4];
            snprintf(label, sizeof(label), "%s%s", e->name, e->is_dir ? "/" : "");
            fm_buf_text_fit(b, label, name_w);
            if (show_sz) {
                char sz[24];
                if (e->is_dir)
                    snprintf(sz, sizeof(sz), "<DIR>");
                else
                    fm_format_size(e->size, sz, sizeof(sz));
                fm_buf_fg(b, app->cfg.fg_muted);
                fm_buf_appendf(b, "%8s ", sz);
            }
        } else {
            fm_buf_fg(b, app->cfg.fg_muted);
            fm_buf_text_fit(b, (line_idx == 0 && app->prev_dir.count == 0) ? " (empty dir)" : "",
                            rw);
        }
        return;
    }

    int idx = line_idx + app->prev_scroll;
    if (idx >= 0 && idx < app->prev_count) {
        if (rw >= 30) {
            fm_buf_fg(b, app->cfg.fg_muted);
            fm_buf_appendf(b, "%4d ", idx + 1);
            fm_buf_fg(b, app->cfg.border_subtle);
            fm_buf_append(b, "│ ", strlen("│ "));
            fm_buf_fg(b, app->cfg.fg_secondary);
            fm_buf_text_fit(b, app->prev_lines[idx], rw - 7);
        } else {
            fm_buf_fg(b, app->cfg.fg_secondary);
            fm_buf_text_fit(b, app->prev_lines[idx], rw);
        }
    } else {
        fm_buf_text_fit(b, "", rw);
    }
}

static void draw_menu(App* app, FmBuf* b) {
    if (!app->menu_open)
        return;
    int mw = MENU_WIDTH;
    int mh = MENU_COUNT + 2;
    int x = app->menu_x;
    int y = app->menu_y;
    if (x + mw >= app->cols)
        x = app->cols - mw - 1;
    if (y + mh >= app->rows)
        y = app->rows - mh - 1;
    if (x < 0)
        x = 0;
    if (y < 1)
        y = 1;
    app->menu_x = x;
    app->menu_y = y;

    fm_buf_bg(b, app->cfg.bg_elevated);
    fm_buf_fg(b, app->cfg.border_strong);
    fm_buf_move(b, y, x);
    fm_buf_append(b, "┌", strlen("┌"));
    for (int i = 0; i < mw - 2; i++)
        fm_buf_append(b, "─", strlen("─"));
    fm_buf_append(b, "┐", strlen("┐"));

    for (int i = 0; i < MENU_COUNT; i++) {
        fm_buf_move(b, y + 1 + i, x);
        fm_buf_bg(b, app->cfg.bg_elevated);
        fm_buf_fg(b, app->cfg.border_strong);
        fm_buf_append(b, "│", strlen("│"));
        if (i == app->menu_sel) {
            fm_buf_bg(b, app->cfg.accent_soft);
            fm_buf_fg(b, app->cfg.fg_primary);
        } else {
            fm_buf_bg(b, app->cfg.bg_elevated);
            fm_buf_fg(b, app->cfg.fg_primary);
        }
        fm_buf_append(b, " ", 1);
        fm_buf_text_fit(b, MENU_ITEMS[i], mw - 3);
        fm_buf_bg(b, app->cfg.bg_elevated);
        fm_buf_fg(b, app->cfg.border_strong);
        fm_buf_append(b, "│", strlen("│"));
    }

    fm_buf_move(b, y + MENU_COUNT + 1, x);
    fm_buf_bg(b, app->cfg.bg_elevated);
    fm_buf_fg(b, app->cfg.border_strong);
    fm_buf_append(b, "└", strlen("└"));
    for (int i = 0; i < mw - 2; i++)
        fm_buf_append(b, "─", strlen("─"));
    fm_buf_append(b, "┘", strlen("┘"));
}

static void draw_footer(App* app, FmBuf* b) {
    fm_buf_move(b, app->rows - 1, 0);
    fm_buf_bg(b, app->cfg.bg_bar);

    char left[320] = "";
    char right[160] = "";

    if (app->filtering) {
        fm_buf_fg(b, app->cfg.warning);
        snprintf(left, sizeof(left), " /%s_", app->filter);
        fm_buf_text_fit(b, left, app->cols);
        return;
    }

    const FmEntry* ae = active_entry(app, NULL, 0);
    if (app->status[0]) {
        snprintf(left, sizeof(left), " %s", app->status);
    } else if (ae) {
        char open_act[48], edit_act[48];
        resolve_action_label(app, ae, 0, open_act, sizeof(open_act));
        resolve_action_label(app, ae, 1, edit_act, sizeof(edit_act));
        if (!ae->is_dir && app->cols >= 64)
            snprintf(left, sizeof(left), " %s   Open:%s   Edit:%s", ae->name, open_act, edit_act);
        else
            snprintf(left, sizeof(left), " %s", ae->name);
    } else {
        snprintf(left, sizeof(left), " (empty)%s", app->filter[0] ? "  [filtered]" : "");
    }

    const char* hints =
        app->cols >= 112 ? "Enter:Open  e:Edit  r:Refresh  /:Filter  q:Quit   "
                         : (app->cols >= 84 ? "e:Edit  r:Refresh  q:Quit   " : "");
    const char* hid = app->show_hidden ? "Hidden:ON" : "Hidden:OFF";
    if (app->parent_preview_idx >= 0) {
        snprintf(right, sizeof(right), "%s%s  P:%d/%zu  [%s] ", hints, hid,
                 app->parent_preview_idx + 1, app->parent.count, app->cfg.theme_name);
    } else {
        snprintf(right, sizeof(right), "%s%s  %d/%zu  [%s] ", hints, hid,
                 app->cur.count ? app->sel + 1 : 0, app->cur.count, app->cfg.theme_name);
    }
    int rw = fm_utf8_width(right);
    if (rw > app->cols) {
        fm_buf_fg(b, app->cfg.fg_secondary);
        fm_buf_text_fit(b, left, app->cols);
        return;
    }
    int lw = app->cols - rw;
    fm_buf_fg(b, app->cfg.fg_secondary);
    fm_buf_text_fit(b, left, lw);
    fm_buf_fg(b, app->cfg.fg_muted);
    fm_buf_append(b, right, strlen(right));
}

static void draw_too_small(App* app, FmBuf* b) {
    fm_buf_bg(b, app->cfg.bg_canvas);
    for (int y = 0; y < app->rows; y++) {
        fm_buf_move(b, y, 0);
        fm_buf_text_fit(b, "", app->cols);
    }
    const char* msg = "Window too small";
    char dim[64];
    snprintf(dim, sizeof(dim), "(%dx%d, min 24x9)", app->cols, app->rows);
    int cy = app->rows / 2;
    int mlen = (int) strlen(msg);
    int dlen = (int) strlen(dim);
    int mx = (app->cols - mlen) / 2;
    int dx = (app->cols - dlen) / 2;
    if (mx < 0)
        mx = 0;
    if (dx < 0)
        dx = 0;
    if (cy > 0) {
        fm_buf_move(b, cy - 1, mx);
        fm_buf_fg(b, app->cfg.warning);
        fm_buf_text_fit(b, msg, app->cols - mx);
    }
    if (cy < app->rows) {
        fm_buf_move(b, cy, dx);
        fm_buf_fg(b, app->cfg.fg_muted);
        fm_buf_text_fit(b, dim, app->cols - dx);
    }
}

static void draw_card_kv(FmBuf* b, const App* app, int y, int x, int inner_w, const char* key,
                         const char* val, FmRgb val_col) {
    fm_buf_move(b, y, x);
    fm_buf_bg(b, app->cfg.bg_elevated);
    fm_buf_fg(b, app->cfg.border_strong);
    fm_buf_append(b, "│", strlen("│"));
    fm_buf_fg(b, app->cfg.fg_muted);
    fm_buf_appendf(b, " %-8s ", key);
    fm_buf_fg(b, val_col);
    fm_buf_text_fit(b, val, inner_w - 11);
    fm_buf_append(b, " ", 1);
    fm_buf_fg(b, app->cfg.border_strong);
    fm_buf_append(b, "│", strlen("│"));
}

static void draw_preview_info(App* app, FmBuf* b) {
    int rx = app->preview_rect.x;
    int ry = app->preview_rect.y;
    int rw = app->preview_rect.w;
    int rh = app->preview_rect.h;

    fm_buf_bg(b, app->cfg.bg_surface);
    for (int r = 0; r < rh; r++) {
        fm_buf_move(b, ry + r, rx);
        fm_buf_text_fit(b, "", rw);
    }

    char full[PATH_MAX];
    const FmEntry* e = active_entry(app, full, sizeof(full));
    if (!e)
        return;

    const char* dot = strrchr(e->name, '.');
    const char* ext = (dot && dot != e->name && dot[1] != '\0') ? dot + 1 : NULL;
    char type_s[64];
    if (e->is_link)
        snprintf(type_s, sizeof(type_s), "Symlink");
    else if (e->is_exec)
        snprintf(type_s, sizeof(type_s), "Executable");
    else if (e->size > 2 * 1024 * 1024)
        snprintf(type_s, sizeof(type_s), ext ? "Large file (.%s)" : "Large file", ext ? ext : "");
    else
        snprintf(type_s, sizeof(type_s), ext ? "Binary (.%s)" : "Binary", ext ? ext : "");

    char hsz[32], size_s[64];
    fm_format_size(e->size, hsz, sizeof(hsz));
    snprintf(size_s, sizeof(size_s), "%s (%lld B)", hsz, (long long) e->size);

    char mode_s[16];
    fm_format_mode(e->mode, mode_s, sizeof(mode_s));

    struct tm tm_buf;
    char mtime_s[32] = "unknown";
    if (localtime_r(&e->mtime, &tm_buf))
        strftime(mtime_s, sizeof(mtime_s), "%Y-%m-%d %H:%M:%S", &tm_buf);

    char link_s[256] = "";
    if (e->is_link) {
        char link_to[PATH_MAX];
        ssize_t ll = readlink(full, link_to, sizeof(link_to) - 1);
        if (ll > 0) {
            link_to[ll] = '\0';
            snprintf(link_s, sizeof(link_s), "%.240s", link_to);
        }
    }

    char open_act[64], edit_act[64];
    resolve_action_label(app, e, 0, open_act, sizeof(open_act));
    resolve_action_label(app, e, 1, edit_act, sizeof(edit_act));

    int info_rows = 5 + (link_s[0] ? 1 : 0);
    int card_h = info_rows + 5; /* top + info + mid + Open + Edit + bottom */
    int card_w = rw - 4;
    if (card_w > 54)
        card_w = 54;

    if (card_w < 24 || rh < card_h) {
        char simple[5][256];
        snprintf(simple[0], sizeof(simple[0]), "%s", e->name);
        snprintf(simple[1], sizeof(simple[1]), "Type: %s", type_s);
        snprintf(simple[2], sizeof(simple[2]), "Size: %s", size_s);
        snprintf(simple[3], sizeof(simple[3]), "Mode: %s", mode_s);
        snprintf(simple[4], sizeof(simple[4]), "Modified: %s", mtime_s);
        int sy = ry + (rh - 5) / 2;
        for (int i = 0; i < 5; i++) {
            int y = sy + i;
            if (y < ry || y >= ry + rh)
                continue;
            int len = fm_utf8_width(simple[i]);
            int x = rx + (len < rw ? (rw - len) / 2 : 0);
            fm_buf_move(b, y, x);
            fm_buf_fg(b, i == 0 ? app->cfg.fg_primary : app->cfg.fg_secondary);
            fm_buf_text_fit(b, simple[i], rw - (x - rx));
        }
        return;
    }

    int inner_w = card_w - 2;
    int x0 = rx + (rw - card_w) / 2;
    int y0 = ry + (rh - card_h) / 2;
    int y = y0;

    /* Card top border with centered title */
    fm_buf_move(b, y++, x0);
    fm_buf_bg(b, app->cfg.bg_elevated);
    fm_buf_fg(b, app->cfg.border_strong);
    fm_buf_append(b, "┌", strlen("┌"));
    const char* title = " File Info ";
    int tlen = (int) strlen(title);
    int left_dashes = (inner_w - tlen) / 2;
    int right_dashes = inner_w - tlen - left_dashes;
    for (int i = 0; i < left_dashes; i++)
        fm_buf_append(b, "─", strlen("─"));
    fm_buf_fg(b, app->cfg.brand);
    fm_buf_append(b, title, (size_t) tlen);
    fm_buf_fg(b, app->cfg.border_strong);
    for (int i = 0; i < right_dashes; i++)
        fm_buf_append(b, "─", strlen("─"));
    fm_buf_append(b, "┐", strlen("┐"));

    draw_card_kv(b, app, y++, x0, inner_w, "Name", e->name, app->cfg.fg_primary);
    draw_card_kv(b, app, y++, x0, inner_w, "Type", type_s, app->cfg.fg_secondary);
    draw_card_kv(b, app, y++, x0, inner_w, "Size", size_s, app->cfg.fg_secondary);
    draw_card_kv(b, app, y++, x0, inner_w, "Mode", mode_s, app->cfg.fg_secondary);
    draw_card_kv(b, app, y++, x0, inner_w, "Modified", mtime_s, app->cfg.fg_secondary);
    if (link_s[0])
        draw_card_kv(b, app, y++, x0, inner_w, "Link", link_s, app->cfg.accent);

    /* Card divider */
    fm_buf_move(b, y++, x0);
    fm_buf_bg(b, app->cfg.bg_elevated);
    fm_buf_fg(b, app->cfg.border_strong);
    fm_buf_append(b, "├", strlen("├"));
    for (int i = 0; i < inner_w; i++)
        fm_buf_append(b, "─", strlen("─"));
    fm_buf_append(b, "┤", strlen("┤"));

    draw_card_kv(b, app, y++, x0, inner_w, "Open", open_act, app->cfg.brand);
    draw_card_kv(b, app, y++, x0, inner_w, "Edit", edit_act, app->cfg.accent);

    /* Card bottom border */
    fm_buf_move(b, y, x0);
    fm_buf_bg(b, app->cfg.bg_elevated);
    fm_buf_fg(b, app->cfg.border_strong);
    fm_buf_append(b, "└", strlen("└"));
    for (int i = 0; i < inner_w; i++)
        fm_buf_append(b, "─", strlen("─"));
    fm_buf_append(b, "┘", strlen("┘"));
}

static void render(App* app) {
    compute_layout(app);
    FmBuf* buf = &app->buf;

    if (app->layout == LAYOUT_TOO_SMALL) {
        draw_too_small(app, buf);
        fm_buf_reset(buf);
        fm_buf_flush(buf);
        return;
    }

    ensure_scroll(app);
    draw_header(app, buf);
    draw_panel_headers(app, buf);

    int previewing_parent = (app->parent_preview_idx >= 0 &&
                             (size_t) app->parent_preview_idx < app->parent.count);
    if (app->parent_rect.w > 0) {
        int ph = app->parent_rect.h;
        int parent_sel = previewing_parent ? app->parent_preview_idx
                                           : fm_dir_find_index(&app->parent, base_of(app->cwd));
        int parent_scroll = compute_parent_scroll(app, parent_sel);
        for (int r = 0; r < ph; r++) {
            int y = app->parent_rect.y + r;
            int pi = r + parent_scroll;
            const FmEntry* pe =
                (pi >= 0 && (size_t) pi < app->parent.count) ? &app->parent.items[pi] : NULL;
            draw_row(app, buf, y, app->parent_rect.x, app->parent_rect.w, pe, pi == parent_sel, 0,
                     previewing_parent);
            fm_buf_move(buf, y, app->cur_rect.x - 1);
            fm_buf_bg(buf, app->cfg.bg_canvas);
            fm_buf_fg(buf, app->cfg.border_subtle);
            fm_buf_append(buf, "│", strlen("│"));
        }
    }

    int show_sb = has_cur_scrollbar(app);
    int cur_draw_w = show_sb ? app->cur_rect.w - 1 : app->cur_rect.w;
    int sb_ty = 0, sb_th = 0;
    if (show_sb)
        calc_scrollbar((int) app->cur.count, app->cur_rect.h, app->scroll, &sb_ty, &sb_th);

    for (int r = 0; r < app->cur_rect.h; r++) {
        int y = app->cur_rect.y + r;
        if (previewing_parent) {
            draw_row(app, buf, y, app->cur_rect.x, cur_draw_w, NULL, 0, 0, 0);
        } else {
            int ci = r + app->scroll;
            const FmEntry* ce =
                (ci >= 0 && (size_t) ci < app->cur.count) ? &app->cur.items[ci] : NULL;
            draw_row(app, buf, y, app->cur_rect.x, cur_draw_w, ce, ci == app->sel, 1, 1);
        }
        if (show_sb) {
            int in_thumb = (r >= sb_ty && r < sb_ty + sb_th);
            fm_buf_move(buf, y, app->cur_rect.x + app->cur_rect.w - 1);
            fm_buf_bg(buf, app->cfg.bg_canvas);
            if (in_thumb) {
                fm_buf_fg(buf,
                          app->dragging_scrollbar ? app->cfg.accent : app->cfg.border_strong);
                fm_buf_append(buf, "┃", strlen("┃"));
            } else {
                fm_buf_fg(buf, app->cfg.border_subtle);
                fm_buf_append(buf, "·", strlen("·"));
            }
        }
    }

    if (app->preview_rect.w > 0 && app->preview_rect.h > 0) {
        if (app->hdiv_y >= 0) {
            fm_buf_move(buf, app->hdiv_y, 0);
            fm_buf_bg(buf, app->cfg.bg_canvas);
            fm_buf_fg(buf, app->cfg.border_subtle);
            for (int x = 0; x < app->cols; x++) {
                if (app->parent_rect.w > 0 && x == app->cur_rect.x - 1)
                    fm_buf_append(buf, "┴", strlen("┴"));
                else
                    fm_buf_append(buf, "─", strlen("─"));
            }
            draw_preview_header(app, buf, app->hdiv_y + 1, 0, app->cols);
        }
        if (app->hdiv_y < 0) {
            for (int r = 0; r < app->preview_rect.h; r++) {
                fm_buf_move(buf, app->preview_rect.y + r, app->preview_rect.x - 1);
                fm_buf_bg(buf, app->cfg.bg_canvas);
                fm_buf_fg(buf, app->cfg.border_subtle);
                fm_buf_append(buf, "│", strlen("│"));
            }
        }
        if (app->prev_is_binary && !app->prev_is_dir) {
            draw_preview_info(app, buf);
        } else {
            for (int r = 0; r < app->preview_rect.h; r++)
                draw_preview_row(app, buf, app->preview_rect.y + r, r);
        }
    }

    draw_footer(app, buf);
    draw_menu(app, buf);
    fm_buf_reset(buf);
    fm_buf_flush(buf);
}

static void run_menu_action(App* app, int idx) {
    app->menu_open = 0;
    switch (idx) {
    case 0:
        activate_selected(app, 0);
        break;
    case 1:
        activate_selected(app, 1);
        break;
    case 2:
        refresh_current(app, "Refreshed");
        break;
    case 3:
        app->show_hidden = !app->show_hidden;
        refresh_current(app, app->show_hidden ? "Hidden: ON" : "Hidden: OFF");
        break;
    case 4: {
        const char* home = getenv("HOME");
        if (home && home[0])
            chdir_to(app, home, NULL);
        break;
    }
    case 5:
        app->running = 0;
        break;
    default:
        break;
    }
}

static int handle_mouse(App* app, const FmEvent* ev) {
    if (ev->mouse == FM_MOUSE_RELEASE) {
        if (app->dragging_scrollbar) {
            app->dragging_scrollbar = 0;
            return 1;
        }
        return 0;
    }

    if (app->layout == LAYOUT_TOO_SMALL)
        return 0;

    if (ev->mouse == FM_MOUSE_MOVE) {
        if (app->dragging_scrollbar) {
            scroll_to_scrollbar_y(app, ev->my);
            return 1;
        }
        if (!app->menu_open)
            return 0;
        int mw = MENU_WIDTH;
        int mh = MENU_COUNT + 2;
        if (ev->mx >= app->menu_x && ev->mx < app->menu_x + mw && ev->my > app->menu_y &&
            ev->my < app->menu_y + mh - 1) {
            int nsel = ev->my - app->menu_y - 1;
            if (nsel != app->menu_sel) {
                app->menu_sel = nsel;
                return 1;
            }
        }
        return 0;
    }

    if (app->menu_open) {
        int mw = MENU_WIDTH;
        int mh = MENU_COUNT + 2;
        if (ev->mouse == FM_MOUSE_LEFT_PRESS && ev->mx >= app->menu_x &&
            ev->mx < app->menu_x + mw && ev->my > app->menu_y &&
            ev->my < app->menu_y + mh - 1) {
            run_menu_action(app, ev->my - app->menu_y - 1);
        } else {
            app->menu_open = 0;
        }
        return 1;
    }

    if (ev->mouse == FM_MOUSE_WHEEL_UP) {
        int in_prev = rect_contains(app->preview_rect, ev->mx, ev->my) ||
                      (rect_contains(app->parent_rect, ev->mx, ev->my) &&
                       app->parent_preview_idx >= 0);
        int page_h = in_prev ? app->preview_rect.h : app->cur_rect.h;
        int step = wheel_step(app, -1, ev->mod, page_h);
        if (in_prev) {
            app->prev_scroll -= step;
            if (app->prev_scroll < 0)
                app->prev_scroll = 0;
        } else {
            if (app->parent_preview_idx >= 0)
                app->parent_preview_idx = -1;
            app->sel -= step;
            if (app->sel < 0)
                app->sel = 0;
            update_preview(app);
        }
        return 1;
    }
    if (ev->mouse == FM_MOUSE_WHEEL_DOWN) {
        int in_prev = rect_contains(app->preview_rect, ev->mx, ev->my) ||
                      (rect_contains(app->parent_rect, ev->mx, ev->my) &&
                       app->parent_preview_idx >= 0);
        int page_h = in_prev ? app->preview_rect.h : app->cur_rect.h;
        int step = wheel_step(app, 1, ev->mod, page_h);
        if (in_prev) {
            int prev_h = app->preview_rect.h > 0 ? app->preview_rect.h : 1;
            int max_s = (app->prev_is_dir ? (int) app->prev_dir.count : app->prev_count) - prev_h;
            if (max_s < 0)
                max_s = 0;
            app->prev_scroll += step;
            if (app->prev_scroll > max_s)
                app->prev_scroll = max_s;
        } else if (app->cur.count > 0) {
            if (app->parent_preview_idx >= 0)
                app->parent_preview_idx = -1;
            app->sel += step;
            if ((size_t) app->sel >= app->cur.count)
                app->sel = (int) app->cur.count - 1;
            update_preview(app);
        }
        return 1;
    }

    if (ev->mouse == FM_MOUSE_RIGHT_PRESS) {
        app->dragging_scrollbar = 0;
        if (rect_contains(app->parent_rect, ev->mx, ev->my)) {
            int parent_sel = (app->parent_preview_idx >= 0)
                                 ? app->parent_preview_idx
                                 : fm_dir_find_index(&app->parent, base_of(app->cwd));
            int parent_scroll = compute_parent_scroll(app, parent_sel);
            int idx = parent_scroll + (ev->my - app->parent_rect.y);
            if (idx >= 0 && (size_t) idx < app->parent.count && !app->parent.items[idx].is_dir) {
                app->parent_preview_idx = idx;
                update_preview(app);
            }
        } else if (rect_contains(app->cur_rect, ev->mx, ev->my)) {
            app->parent_preview_idx = -1;
            int idx = app->scroll + (ev->my - app->cur_rect.y);
            if (idx >= 0 && (size_t) idx < app->cur.count) {
                app->sel = idx;
            }
            update_preview(app);
        }
        app->menu_open = 1;
        app->menu_x = ev->mx;
        app->menu_y = ev->my;
        app->menu_sel = 0;
        return 1;
    }

    if (ev->mouse != FM_MOUSE_LEFT_PRESS)
        return 0;

    if (ev->my == 0) {
        for (int i = 0; i < app->ncrumbs; i++) {
            if (ev->mx >= app->crumbs[i].x0 && ev->mx <= app->crumbs[i].x1) {
                chdir_to(app, app->crumbs[i].path, NULL);
                return 1;
            }
        }
        return 0;
    }

    if (rect_contains(app->parent_rect, ev->mx, ev->my)) {
        int parent_sel = (app->parent_preview_idx >= 0)
                             ? app->parent_preview_idx
                             : fm_dir_find_index(&app->parent, base_of(app->cwd));
        int parent_scroll = compute_parent_scroll(app, parent_sel);
        int idx = parent_scroll + (ev->my - app->parent_rect.y);
        if (idx >= 0 && (size_t) idx < app->parent.count) {
            if (app->parent.items[idx].is_dir) {
                char target[PATH_MAX];
                if (strcmp(app->parent_dir, "/") == 0)
                    snprintf(target, sizeof(target), "/%s", app->parent.items[idx].name);
                else if (snprintf(target, sizeof(target), "%s/%s", app->parent_dir,
                                  app->parent.items[idx].name) >= (int) sizeof(target))
                    return 0;
                chdir_to(app, target, NULL);
                return 1;
            }
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            int dbl = (idx == app->last_parent_click_row &&
                       timespec_diff_ms(now, app->last_parent_click_ts) < 400);
            app->last_parent_click_row = idx;
            app->last_parent_click_ts = now;
            app->parent_preview_idx = idx;
            update_preview(app);
            if (dbl)
                activate_selected(app, 0);
            return 1;
        }
        return 0;
    }

    if (rect_contains(app->cur_rect, ev->mx, ev->my)) {
        if (has_cur_scrollbar(app) && ev->mx == app->cur_rect.x + app->cur_rect.w - 1) {
            app->dragging_scrollbar = 1;
            scroll_to_scrollbar_y(app, ev->my);
            return 1;
        }
        if (app->parent_preview_idx >= 0) {
            app->parent_preview_idx = -1;
            update_preview(app);
        }
        int idx = app->scroll + (ev->my - app->cur_rect.y);
        if (idx >= 0 && (size_t) idx < app->cur.count) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            int dbl = (idx == app->last_click_row &&
                       timespec_diff_ms(now, app->last_click_ts) < 400);
            app->last_click_row = idx;
            app->last_click_ts = now;
            app->sel = idx;
            update_preview(app);
            if (dbl)
                activate_selected(app, 0);
        }
        return 1;
    }
    return 0;
}

static void handle_key(App* app, int key) {
    if (app->layout == LAYOUT_TOO_SMALL) {
        if (key == 'q')
            app->running = 0;
        return;
    }

    if (app->menu_open) {
        if (key == FM_KEY_ESC || key == 'q')
            app->menu_open = 0;
        else if (key == 'j' || key == FM_KEY_DOWN)
            app->menu_sel = (app->menu_sel + 1) % MENU_COUNT;
        else if (key == 'k' || key == FM_KEY_UP)
            app->menu_sel = (app->menu_sel + MENU_COUNT - 1) % MENU_COUNT;
        else if (key == FM_KEY_ENTER)
            run_menu_action(app, app->menu_sel);
        return;
    }

    if (app->filtering) {
        size_t len = strlen(app->filter);
        if (key == FM_KEY_ESC) {
            app->filter[0] = '\0';
            app->filtering = 0;
            reload_dirs(app, NULL);
        } else if (key == FM_KEY_ENTER) {
            app->filtering = 0;
        } else if (key == FM_KEY_BACKSPACE) {
            if (len > 0)
                app->filter[len - 1] = '\0';
            reload_dirs(app, NULL);
        } else if (key >= 32 && key < 127 && len + 1 < sizeof(app->filter)) {
            app->filter[len] = (char) key;
            app->filter[len + 1] = '\0';
            reload_dirs(app, NULL);
        }
        return;
    }

    if (app->parent_preview_idx >= 0) {
        if (key == FM_KEY_ESC || key == 'l' || key == FM_KEY_RIGHT) {
            app->parent_preview_idx = -1;
            update_preview(app);
            return;
        }
        if (key == FM_KEY_ENTER) {
            activate_selected(app, 0);
            return;
        }
        if (key == 'e') {
            activate_selected(app, 1);
            return;
        }
        if (key == 'j' || key == FM_KEY_DOWN || key == 'k' || key == FM_KEY_UP || key == 'g' ||
            key == 'G' || key == FM_KEY_HOME || key == FM_KEY_END || key == FM_KEY_PGUP ||
            key == FM_KEY_PGDN || key == 4 || key == 21) {
            app->parent_preview_idx = -1;
            update_preview(app);
        }
    }

    int page = app->cur_rect.h;
    if (page < 1)
        page = 1;

    switch (key) {
    case 'q':
        app->running = 0;
        break;
    case 'j':
    case FM_KEY_DOWN:
        if (app->cur.count > 0 && (size_t) app->sel + 1 < app->cur.count) {
            app->sel++;
            update_preview(app);
        }
        break;
    case 'k':
    case FM_KEY_UP:
        if (app->sel > 0) {
            app->sel--;
            update_preview(app);
        }
        break;
    case 'g':
    case FM_KEY_HOME:
        app->sel = 0;
        update_preview(app);
        break;
    case 'G':
    case FM_KEY_END:
        if (app->cur.count > 0) {
            app->sel = (int) app->cur.count - 1;
            update_preview(app);
        }
        break;
    case FM_KEY_PGUP:
        app->sel -= page;
        if (app->sel < 0)
            app->sel = 0;
        update_preview(app);
        break;
    case FM_KEY_PGDN:
        if (app->cur.count > 0) {
            app->sel += page;
            if ((size_t) app->sel >= app->cur.count)
                app->sel = (int) app->cur.count - 1;
            update_preview(app);
        }
        break;
    case 4: /* Ctrl+d: half-page down */
        if (app->cur.count > 0) {
            int half = page > 1 ? page / 2 : 1;
            app->sel += half;
            if ((size_t) app->sel >= app->cur.count)
                app->sel = (int) app->cur.count - 1;
            update_preview(app);
        }
        break;
    case 21: /* Ctrl+u: half-page up */
    {
        int half = page > 1 ? page / 2 : 1;
        app->sel -= half;
        if (app->sel < 0)
            app->sel = 0;
        update_preview(app);
        break;
    }
    case 'r':
    case FM_KEY_F5:
        refresh_current(app, "Refreshed");
        break;
    case 'h':
    case FM_KEY_LEFT:
        if (strcmp(app->cwd, "/") != 0) {
            char prev[PATH_MAX], old_name[PATH_MAX];
            snprintf(old_name, sizeof(old_name), "%s", base_of(app->cwd));
            parent_of(app->cwd, prev, sizeof(prev));
            chdir_to(app, prev, old_name);
        }
        break;
    case 'l':
    case FM_KEY_RIGHT:
    case FM_KEY_ENTER:
        activate_selected(app, 0);
        break;
    case 'e':
        activate_selected(app, 1);
        break;
    case '.':
        app->show_hidden = !app->show_hidden;
        refresh_current(app, app->show_hidden ? "Hidden: ON" : "Hidden: OFF");
        break;
    case '~': {
        const char* home = getenv("HOME");
        if (home && home[0])
            chdir_to(app, home, NULL);
        break;
    }
    case '/':
        app->filtering = 1;
        app->filter[0] = '\0';
        break;
    case FM_KEY_ESC:
        if (app->filter[0]) {
            app->filter[0] = '\0';
            reload_dirs(app, NULL);
        }
        break;
    default:
        break;
    }
}

int main(int argc, char** argv) {
    FmConfig cfg;
    fm_config_load(&cfg);

    const char* target_arg = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0) {
            printf("dwm-modern-fm %s\n", VERSION);
            fm_config_free(&cfg);
            return 0;
        }
        if (strcmp(argv[i], "--check-config") == 0) {
            printf("theme=%s terminal=%s editor=%s bg_canvas=#%02X%02X%02X accent=#%02X%02X%02X rc_rules=%zu\n",
                   cfg.theme_name, cfg.app_terminal, cfg.app_editor, cfg.bg_canvas.r,
                   cfg.bg_canvas.g, cfg.bg_canvas.b, cfg.accent.r, cfg.accent.g, cfg.accent.b,
                   cfg.rc_count);
            fm_config_free(&cfg);
            return 0;
        }
        if (!target_arg)
            target_arg = argv[i];
    }

    fm_bootstrap_tty(&cfg, argc, argv);

    if (fm_term_enter() != 0) {
        fprintf(stderr, "dwm-modern-fm: failed to enter terminal raw mode\n");
        fm_config_free(&cfg);
        return 1;
    }

    App app;
    memset(&app, 0, sizeof(app));
    app.cfg = cfg;
    app.running = 1;
    app.parent_preview_idx = -1;
    app.last_click_row = -1;
    app.last_parent_click_row = -1;
    fm_buf_init(&app.buf, 32768);

    char start_path[PATH_MAX];
    char start_sel[PATH_MAX] = "";
    if (target_arg) {
        char decoded[PATH_MAX];
        fm_decode_uri(target_arg, decoded, sizeof(decoded));
        struct stat st;
        if (stat(decoded, &st) == 0 && !S_ISDIR(st.st_mode)) {
            char abs[PATH_MAX];
            const char* p = realpath(decoded, abs) ? abs : decoded;
            parent_of(p, start_path, sizeof(start_path));
            snprintf(start_sel, sizeof(start_sel), "%s", base_of(p));
        } else {
            snprintf(start_path, sizeof(start_path), "%s", decoded);
        }
    } else if (!getcwd(start_path, sizeof(start_path))) {
        snprintf(start_path, sizeof(start_path), "/");
    }

    chdir_to(&app, start_path, start_sel[0] ? start_sel : NULL);
    if (app.cwd[0] == '\0') {
        char fallback[PATH_MAX];
        if (!getcwd(fallback, sizeof(fallback)))
            snprintf(fallback, sizeof(fallback), "/");
        chdir_to(&app, fallback, NULL);
    }

    int dirty = 1;
    while (app.running && !fm_term_should_quit()) {
        if (dirty) {
            render(&app);
            dirty = 0;
        }
        FmEvent ev;
        if (fm_read_event(&ev, 250)) {
            if (ev.type == FM_EV_RESIZE) {
                app.dragging_scrollbar = 0;
                dirty = 1;
            } else if (ev.type == FM_EV_KEY) {
                handle_key(&app, ev.key);
                dirty = 1;
            } else if (ev.type == FM_EV_MOUSE) {
                if (handle_mouse(&app, &ev))
                    dirty = 1;
            }
        }
    }

    clear_preview(&app);
    fm_dir_free(&app.parent);
    fm_dir_free(&app.cur);
    fm_config_free(&app.cfg);
    fm_buf_free(&app.buf);
    fm_term_leave();
    return 0;
}
