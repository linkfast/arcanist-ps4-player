// Drawing on both screens with GX2: a 2D batch (rectangles, circles, lines, triangles, pictures, text) for the app's
// screens, over WHBGfx's TV and GamePad buffers. Each screen is drawn in a layout of its own: the GamePad in the 960×544
// layout the Vita player's screens were made for (scaled onto its 854×480), the TV in 1280×720.
// Shaders: src/shaders, compiled ahead on the PC (src/shader.c, tools/compile-shaders.sh), as PRO'VIZ's are.
#ifndef GFX_H
#define GFX_H
#include <stdint.h>

#include "gpu.h"

// Colors as vita2d packs them (A B G R from the top byte down), so the screens' code reads the same on both players.
#define RGBA8(r, g, b, a) ((((uint32_t)(a) & 0xFF) << 24) | (((uint32_t)(b) & 0xFF) << 16) | (((uint32_t)(g) & 0xFF) << 8) | ((uint32_t)(r) & 0xFF))

#ifdef __cplusplus
extern "C" {
#endif

typedef struct gfx_texture gfx_texture;

typedef enum { GFX_TV, GFX_DRC } gfx_screen_t;

// Which layout is on screen: the other one's drawing is skipped (the app's screens are GFX_DRC).
void gfx_show(gfx_screen_t screen);
gfx_screen_t gfx_shown(void);
// The layout's scale onto the screen and its origin there (pixels), for drawing onto the screen directly.
void gfx_layout_transform(float *k, float *x, float *y);

// After gpu_init. False without GPU memory (gfx_error says why).
int gfx_init(void);
const char *gfx_error(void);
void gfx_shutdown(void);

// A frame: gfx_begin, then each screen (gfx_screen ... drawing ... gfx_screen_done), then gfx_end (shows both).
void gfx_begin(void);
// Starts drawing on a screen: cleared to `clear`, its layout's size in *w, *h (may be NULL).
void gfx_screen(gfx_screen_t screen, uint32_t clear, int *w, int *h);
void gfx_screen_done(void);
void gfx_end(void);
// Draws what is batched so far (before drawing with the GPU directly, e.g. the show).
void gfx_flush(void);
// The screen as the target again (after the show drew into its own pictures).
void gfx_restore(void);

// In the screen's layout.
void gfx_rect(float x, float y, float w, float h, uint32_t color);
void gfx_circle(float cx, float cy, float r, uint32_t color);
void gfx_line(float x0, float y0, float x1, float y1, float width, uint32_t color);
void gfx_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t color);
// The picture into the box, tinted (RGBA8(255,255,255,255): as it is).
void gfx_draw(gfx_texture *t, float x, float y, float w, float h, uint32_t tint);
// A part of it (u, v in 0..1).
// A picture of someone else's (the show's), stretched into the box; `flip`: its rows from the bottom.
void gfx_draw_image(const GpuImage *img, float x, float y, float w, float h, int flip);
void gfx_draw_part(gfx_texture *t, float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t tint);
// Only inside this rectangle (the layout's), until gfx_noclip.
void gfx_clip(int x, int y, int w, int h);
void gfx_noclip(void);

// Text (UTF-8) with the console's own font. `size` in layout pixels (the Vita's scale 1.0 is 20).
void gfx_text(float x, float baseline, uint32_t color, float size, const char *text);
float gfx_text_width(float size, const char *text);

// Pictures: RGBA, rows from the top. gfx_texture_new with NULL pixels makes a black one to fill with gfx_texture_pixels
// (the row pitch in pixels in *pitch) and gfx_texture_changed.
gfx_texture *gfx_texture_new(int w, int h, const uint32_t *rgba);
uint32_t *gfx_texture_pixels(gfx_texture *t, int *pitch);
void gfx_texture_changed(gfx_texture *t);
// A JPEG or PNG; NULL when it can't be read.
gfx_texture *gfx_texture_load(const void *data, int size);
int gfx_texture_width(const gfx_texture *t);
int gfx_texture_height(const gfx_texture *t);
// Nearest pixel instead of smooth (QR codes).
void gfx_texture_nearest(gfx_texture *t, int nearest);
// Freed once the GPU is done with it (the end of the frame).
void gfx_texture_free(gfx_texture *t);

// GPU memory, aligned (gpu_mem_alloc).
void *gfx_alloc(uint32_t size, uint32_t align);
void gfx_free(void *p);

#ifdef __cplusplus
}
#endif
#endif
