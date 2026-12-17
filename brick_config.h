#ifndef BRICK_CONFIG_H
#define BRICK_CONFIG_H
#include <stdint.h>
#include <stddef.h>

#define BRICK_MAX_ROMS 16

typedef struct {
    char     name[256];
    char     face_path[1024];
    char     rom_path[1024];
    char     core[32];
    uint32_t clock;
    float    motion_blur;
    float    ghost_segments;
    int      shadow;
    uint8_t  pa_pullup;
    uint8_t  btn_mask[4];
} brick_config;

#ifdef __cplusplus
extern "C" {
#endif

extern brick_config g_bricks[BRICK_MAX_ROMS];
extern int  g_brick_count;

int  brick_scan(const char *romdir);
int  brick_load_one(const char *brick_path, brick_config *cfg);
void brick_dir_of(const char *path, char *out, size_t n);

#ifdef __cplusplus
}
#endif
#endif
