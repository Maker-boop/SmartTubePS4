#ifndef SMARTTUBE_FONT_RENDERER_H
#define SMARTTUBE_FONT_RENDERER_H
#include <stdint.h>
int font_renderer_init(const char *path);
void font_renderer_shutdown(void);
int font_renderer_ready(void);
int font_renderer_measure(const char *text,int pixel_height);
int font_renderer_draw(uint32_t *framebuffer,int width,int height,int x,int y,
                       const char *text,int pixel_height,uint32_t color,int clip_right);
#endif
