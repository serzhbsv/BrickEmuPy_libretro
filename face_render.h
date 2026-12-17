#ifndef FACE_RENDER_H
#define FACE_RENDER_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int  face_load(const char *svg_path, float motion_blur, float ghost_segments, int shadow);
int  face_ready(void);
int  face_width(void);
int  face_height(void);
void face_frame(const uint8_t *lcdram, uint32_t *dst);
void face_free(void);

#ifdef __cplusplus
}
#endif
#endif
