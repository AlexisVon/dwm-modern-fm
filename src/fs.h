#ifndef DWM_MODERN_FM_FS_H
#define DWM_MODERN_FM_FS_H

#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

typedef struct {
    char* name;
    int is_dir;
    int is_link;
    int is_exec;
    off_t size;
    mode_t mode;
    time_t mtime;
} FmEntry;

typedef struct {
    FmEntry* items;
    size_t count;
    size_t cap;
    int err;
} FmDir;

void fm_dir_free(FmDir* d);
int fm_dir_load(FmDir* d, const char* path, int show_hidden, const char* filter);
int fm_dir_find_index(const FmDir* d, const char* name);
int fm_is_binary_file(const char* path);
int fm_preview_file(const char* path, char** lines, int max_lines, int max_cols, int* is_binary);
void fm_preview_free(char** lines, int count);
void fm_format_size(off_t sz, char* buf, size_t cap);
void fm_format_mode(mode_t mode, char* buf, size_t cap);
void fm_decode_uri(const char* input, char* out, size_t cap);

#endif
