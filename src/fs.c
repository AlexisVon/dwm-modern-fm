#include "fs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char* xstrdup(const char* s) {
    size_t n = strlen(s) + 1;
    char* p = malloc(n);
    if (!p)
        return NULL;
    memcpy(p, s, n);
    return p;
}

static int str_contains_ci(const char* hay, const char* needle) {
    if (!needle || !needle[0])
        return 1;
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char) p[i]) == tolower((unsigned char) needle[i]))
            i++;
        if (i == nlen)
            return 1;
    }
    return 0;
}

static int cmp_entry(const void* a, const void* b) {
    const FmEntry* ea = (const FmEntry*) a;
    const FmEntry* eb = (const FmEntry*) b;
    if (ea->is_dir != eb->is_dir)
        return eb->is_dir - ea->is_dir;
    return strcasecmp(ea->name, eb->name);
}

void fm_dir_free(FmDir* d) {
    if (!d)
        return;
    for (size_t i = 0; i < d->count; i++)
        free(d->items[i].name);
    free(d->items);
    d->items = NULL;
    d->count = 0;
    d->cap = 0;
    d->err = 0;
}

int fm_dir_load(FmDir* d, const char* path, int show_hidden, const char* filter) {
    fm_dir_free(d);
    DIR* dir = opendir(path);
    if (!dir) {
        d->err = errno;
        return -1;
    }

    struct dirent* ent;
    while ((ent = readdir(dir)) != NULL) {
        const char* name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            continue;
        if (!show_hidden && name[0] == '.')
            continue;
        if (filter && filter[0] && !str_contains_ci(name, filter))
            continue;

        char full[PATH_MAX];
        if (snprintf(full, sizeof(full), "%s/%s", path, name) >= (int) sizeof(full))
            continue;

        struct stat lst;
        int is_link = 0;
        if (lstat(full, &lst) != 0)
            continue;
        is_link = S_ISLNK(lst.st_mode);

        struct stat st = lst;
        if (is_link) {
            struct stat target;
            if (stat(full, &target) == 0)
                st = target;
        }

        if (d->count == d->cap) {
            size_t ncap = d->cap ? d->cap * 2 : 64;
            FmEntry* nitems = realloc(d->items, ncap * sizeof(FmEntry));
            if (!nitems)
                break;
            d->items = nitems;
            d->cap = ncap;
        }

        FmEntry* e = &d->items[d->count];
        e->name = xstrdup(name);
        if (!e->name)
            break;
        e->is_dir = S_ISDIR(st.st_mode);
        e->is_link = is_link;
        e->is_exec = !e->is_dir && ((st.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0);
        e->size = st.st_size;
        e->mode = lst.st_mode;
        e->mtime = st.st_mtime;
        d->count++;
    }
    closedir(dir);

    if (d->count > 1)
        qsort(d->items, d->count, sizeof(FmEntry), cmp_entry);
    return 0;
}

int fm_dir_find_index(const FmDir* d, const char* name) {
    if (!d || !name || !name[0])
        return -1;
    for (size_t i = 0; i < d->count; i++) {
        if (strcmp(d->items[i].name, name) == 0)
            return (int) i;
    }
    return -1;
}

int fm_is_binary_file(const char* path) {
    FILE* fp = fopen(path, "rb");
    if (!fp)
        return 0;
    unsigned char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf), fp);
    fclose(fp);
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '\0')
            return 1;
    }
    return 0;
}

int fm_preview_file(const char* path, char** lines, int max_lines, int max_cols, int* is_binary) {
    if (is_binary)
        *is_binary = 0;
    if (max_lines <= 0 || max_cols <= 0)
        return 0;

    if (fm_is_binary_file(path)) {
        if (is_binary)
            *is_binary = 1;
        return 0;
    }

    FILE* fp = fopen(path, "r");
    if (!fp)
        return -1;

    int count = 0;
    char raw[1024];
    while (count < max_lines && fgets(raw, sizeof(raw), fp)) {
        size_t len = strlen(raw);
        while (len > 0 && (raw[len - 1] == '\n' || raw[len - 1] == '\r'))
            raw[--len] = '\0';

        char out[1024];
        size_t oi = 0;
        for (size_t i = 0; i < len && oi + 4 < sizeof(out); i++) {
            unsigned char c = (unsigned char) raw[i];
            if (c == '\t') {
                int sp = 4 - (int) (oi % 4);
                while (sp-- > 0 && oi + 1 < sizeof(out))
                    out[oi++] = ' ';
            } else if (c < 0x20 || c == 0x7F) {
                out[oi++] = '.';
            } else {
                out[oi++] = (char) c;
            }
        }
        out[oi] = '\0';
        lines[count] = xstrdup(out);
        if (!lines[count])
            break;
        count++;
    }
    fclose(fp);
    return count;
}

void fm_preview_free(char** lines, int count) {
    for (int i = 0; i < count; i++) {
        free(lines[i]);
        lines[i] = NULL;
    }
}

void fm_format_size(off_t sz, char* buf, size_t cap) {
    if (sz < 0)
        sz = 0;
    if (sz < 1024) {
        snprintf(buf, cap, "%lld B", (long long) sz);
    } else if (sz < 1024 * 1024) {
        snprintf(buf, cap, "%.1f K", (double) sz / 1024.0);
    } else if (sz < 1024LL * 1024 * 1024) {
        snprintf(buf, cap, "%.1f M", (double) sz / (1024.0 * 1024.0));
    } else {
        snprintf(buf, cap, "%.2f G", (double) sz / (1024.0 * 1024.0 * 1024.0));
    }
}

void fm_format_mode(mode_t mode, char* buf, size_t cap) {
    if (cap < 11)
        return;
    buf[0] = S_ISDIR(mode) ? 'd' : (S_ISLNK(mode) ? 'l' : '-');
    buf[1] = (mode & S_IRUSR) ? 'r' : '-';
    buf[2] = (mode & S_IWUSR) ? 'w' : '-';
    buf[3] = (mode & S_IXUSR) ? 'x' : '-';
    buf[4] = (mode & S_IRGRP) ? 'r' : '-';
    buf[5] = (mode & S_IWGRP) ? 'w' : '-';
    buf[6] = (mode & S_IXGRP) ? 'x' : '-';
    buf[7] = (mode & S_IROTH) ? 'r' : '-';
    buf[8] = (mode & S_IWOTH) ? 'w' : '-';
    buf[9] = (mode & S_IXOTH) ? 'x' : '-';
    buf[10] = '\0';
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

void fm_decode_uri(const char* input, char* out, size_t cap) {
    if (!input || cap == 0)
        return;
    const char* s = input;
    if (strncmp(s, "file://", 7) == 0) {
        s += 7;
        if (strncmp(s, "localhost/", 10) == 0)
            s += 9;
    }
    size_t oi = 0;
    while (*s && oi + 1 < cap) {
        if (*s == '%' && s[1] && s[2]) {
            int hi = hex_val(s[1]);
            int lo = hex_val(s[2]);
            if (hi >= 0 && lo >= 0) {
                out[oi++] = (char) ((hi << 4) | lo);
                s += 3;
                continue;
            }
        }
        out[oi++] = *s++;
    }
    out[oi] = '\0';
}
