// gfx.h on the PS4: a 2D batch over src/gpu.c (GNM). Both of the Wii U player's layouts are kept — the app's screens in
// 960×544 (the Vita's) and the "TV" (now playing and the show) in 1280×720 — and each is scaled onto the 1920×1080
// screen; one of them is shown at a time (gfx_show). Text: stb_truetype over Inter (third_party/fonts, OFL), carried in
// the app. Pictures: stb_image (JPEG, PNG).
#include "gfx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gpu.h"
#include "log.h"

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include <stb/stb_truetype.h>
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb/stb_image.h>

// The fonts, carried in the ELF.
__asm__(".section .rodata\n"
        ".balign 16\n"
        ".global font_regular\n"
        "font_regular:\n"
        ".incbin \"third_party/fonts/Inter-Regular.ttf\"\n"
        ".global font_regular_end\n"
        "font_regular_end:\n"
        ".byte 0\n"
        ".text\n");
extern const unsigned char font_regular[], font_regular_end[];

static char error_text[256];

const char *gfx_error(void) { return error_text; }

void *gfx_alloc(uint32_t size, uint32_t align) { return gpu_mem_alloc(size ? size : 4, align); }

void gfx_free(void *p) { gpu_mem_free(p); }

// ── Textures ────────────────────────────────────────────────────────────────────────────────────────────────────────

struct gfx_texture {
    GpuImage img;
    int foreign; // someone else's memory (the show's picture): not freed here
    gfx_texture *next_free;
};

static gfx_texture *white, *atlas, *to_free;

gfx_texture *gfx_texture_new(int w, int h, const uint32_t *rgba)
{
    gfx_texture *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    if (gpu_image_create(&t->img, (uint32_t)w, (uint32_t)h) != 0) {
        free(t);
        return NULL;
    }
    if (rgba) {
        uint32_t *dst = t->img.mem;
        for (int y = 0; y < h; y++)
            memcpy(dst + (size_t)y * t->img.pitch, rgba + (size_t)y * w, (size_t)w * 4);
    }
    return t;
}

uint32_t *gfx_texture_pixels(gfx_texture *t, int *pitch)
{
    if (pitch)
        *pitch = (int)t->img.pitch;
    return t->img.mem;
}

// The GPU's texture caches are dropped at the start of every frame (gpu_begin_frame): nothing to do.
void gfx_texture_changed(gfx_texture *t) { (void)t; }

int gfx_texture_width(const gfx_texture *t) { return t ? (int)t->img.width : 0; }

int gfx_texture_height(const gfx_texture *t) { return t ? (int)t->img.height : 0; }

void gfx_texture_nearest(gfx_texture *t, int nearest)
{
    if (t)
        t->img.nearest = nearest;
}

void gfx_texture_free(gfx_texture *t)
{
    if (!t)
        return;
    t->next_free = to_free;
    to_free = t;
}

gfx_texture *gfx_texture_load(const void *data, int size)
{
    int w, h, n;
    unsigned char *px = stbi_load_from_memory(data, size, &w, &h, &n, 4);
    if (!px)
        return NULL;
    gfx_texture *t = NULL;
    if (w > 0 && h > 0 && w <= 4096 && h <= 4096)
        t = gfx_texture_new(w, h, (const uint32_t *)px);
    stbi_image_free(px);
    return t;
}

// ── The batch ───────────────────────────────────────────────────────────────────────────────────────────────────────

static gfx_screen_t shown = GFX_DRC, current = GFX_DRC;
static int drawing;         // the screen being drawn is the one shown
static float layout_w = 960, layout_h = 544;
static float scale = 1, off_x = 0, off_y = 0;
static gfx_texture *batch_tex;
static uint32_t batch_first, batch_count;
static int in_frame;

void gfx_show(gfx_screen_t screen) { shown = screen; }

gfx_screen_t gfx_shown(void) { return shown; }

void gfx_flush(void)
{
    if (batch_count && batch_tex)
        gpu_draw(batch_tex == white ? NULL : &batch_tex->img, GPU_ALPHA, 1.0f / 255, 1.0f / 255, batch_first, batch_count);
    batch_count = 0;
}

static GpuVertex *reserve(int n, gfx_texture *t)
{
    if (!drawing)
        return NULL;
    if (t != batch_tex) {
        gfx_flush();
        batch_tex = t;
    }
    uint32_t first;
    GpuVertex *v = gpu_vertices((uint32_t)n, &first);
    if (!v)
        return NULL;
    if (!batch_count)
        batch_first = first;
    batch_count += (uint32_t)n;
    return v;
}

static inline void put(GpuVertex *v, gfx_texture *t, float x, float y, float u, float vv, uint32_t c)
{
    v->x = off_x + x * scale;
    v->y = off_y + y * scale;
    v->u = u * (float)t->img.width;
    v->v = vv * (float)t->img.height;
    v->rgba[0] = (uint8_t)c;
    v->rgba[1] = (uint8_t)(c >> 8);
    v->rgba[2] = (uint8_t)(c >> 16);
    v->rgba[3] = (uint8_t)(c >> 24);
}

void gfx_restore(void)
{
    batch_tex = NULL;
    batch_count = 0;
    gpu_restore_state();
    gpu_target(gpu_screen());
}

void gfx_rect(float x, float y, float w, float h, uint32_t c)
{
    GpuVertex *v = reserve(6, white);
    if (!v)
        return;
    put(v + 0, white, x, y, 0.5f, 0.5f, c);
    put(v + 1, white, x + w, y, 0.5f, 0.5f, c);
    put(v + 2, white, x, y + h, 0.5f, 0.5f, c);
    put(v + 3, white, x + w, y, 0.5f, 0.5f, c);
    put(v + 4, white, x + w, y + h, 0.5f, 0.5f, c);
    put(v + 5, white, x, y + h, 0.5f, 0.5f, c);
}

void gfx_triangle(float x0, float y0, float x1, float y1, float x2, float y2, uint32_t c)
{
    GpuVertex *v = reserve(3, white);
    if (!v)
        return;
    put(v + 0, white, x0, y0, 0.5f, 0.5f, c);
    put(v + 1, white, x1, y1, 0.5f, 0.5f, c);
    put(v + 2, white, x2, y2, 0.5f, 0.5f, c);
}

void gfx_circle(float cx, float cy, float r, uint32_t c)
{
    int n = (int)(r * scale * 0.9f);
    n = n < 12 ? 12 : n > 96 ? 96 : n;
    GpuVertex *v = reserve(n * 3, white);
    if (!v)
        return;
    float step = 6.2831853f / (float)n;
    float px = cx + r, py = cy;
    for (int i = 1; i <= n; i++) {
        float x = cx + cosf(step * (float)i) * r, y = cy + sinf(step * (float)i) * r;
        put(v++, white, cx, cy, 0.5f, 0.5f, c);
        put(v++, white, px, py, 0.5f, 0.5f, c);
        put(v++, white, x, y, 0.5f, 0.5f, c);
        px = x;
        py = y;
    }
}

void gfx_line(float x0, float y0, float x1, float y1, float width, uint32_t c)
{
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
    if (len <= 0.0f)
        return;
    float nx = -dy / len * width * 0.5f, ny = dx / len * width * 0.5f;
    GpuVertex *v = reserve(6, white);
    if (!v)
        return;
    put(v + 0, white, x0 + nx, y0 + ny, 0.5f, 0.5f, c);
    put(v + 1, white, x1 + nx, y1 + ny, 0.5f, 0.5f, c);
    put(v + 2, white, x0 - nx, y0 - ny, 0.5f, 0.5f, c);
    put(v + 3, white, x1 + nx, y1 + ny, 0.5f, 0.5f, c);
    put(v + 4, white, x1 - nx, y1 - ny, 0.5f, 0.5f, c);
    put(v + 5, white, x0 - nx, y0 - ny, 0.5f, 0.5f, c);
}

void gfx_draw_part(gfx_texture *t, float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t tint)
{
    if (!t)
        return;
    GpuVertex *v = reserve(6, t);
    if (!v)
        return;
    put(v + 0, t, x, y, u0, v0, tint);
    put(v + 1, t, x + w, y, u1, v0, tint);
    put(v + 2, t, x, y + h, u0, v1, tint);
    put(v + 3, t, x + w, y, u1, v0, tint);
    put(v + 4, t, x + w, y + h, u1, v1, tint);
    put(v + 5, t, x, y + h, u0, v1, tint);
}

void gfx_draw(gfx_texture *t, float x, float y, float w, float h, uint32_t tint)
{
    gfx_draw_part(t, x, y, w, h, 0.0f, 0.0f, 1.0f, 1.0f, tint);
}

void gfx_draw_image(const GpuImage *img, float x, float y, float w, float h, int flip)
{
    static gfx_texture wrap;
    gfx_flush();
    wrap.img = *img;
    wrap.foreign = 1;
    gfx_draw_part(&wrap, x, y, w, h, 0.0f, flip ? 1.0f : 0.0f, 1.0f, flip ? 0.0f : 1.0f, RGBA8(255, 255, 255, 255));
    gfx_flush();
    batch_tex = NULL;
}

void gfx_clip(int x, int y, int w, int h)
{
    gfx_flush();
    if (!drawing)
        return;
    int x0 = (int)floorf(off_x + (float)x * scale), y0 = (int)floorf(off_y + (float)y * scale);
    int x1 = (int)ceilf(off_x + (float)(x + w) * scale), y1 = (int)ceilf(off_y + (float)(y + h) * scale);
    gpu_scissor(x0, y0, x1 - x0, y1 - y0);
}

void gfx_noclip(void)
{
    gfx_flush();
    if (drawing)
        gpu_scissor_off();
}

// ── Text ────────────────────────────────────────────────────────────────────────────────────────────────────────────

#define ATLAS 2048
#define GLYPHS 16384

typedef struct {
    uint32_t cp;
    uint16_t px;
    uint16_t used;
    int16_t x, y, w, h; // in the atlas
    int16_t left, top;  // bearing, pixels
    float advance;      // pixels
} glyph_rec;

static stbtt_fontinfo font;
static int font_ok;
static glyph_rec glyphs[GLYPHS];
static int shelf_x, shelf_y, shelf_h, glyph_count;
static uint8_t *glyph_tmp;

static void atlas_reset(void)
{
    memset(glyphs, 0, sizeof glyphs);
    shelf_x = shelf_y = shelf_h = 0;
    glyph_count = 0;
    memset(atlas->img.mem, 0, (size_t)atlas->img.pitch * ATLAS * 4);
}

static const glyph_rec *glyph(uint32_t cp, int px)
{
    if (!font_ok)
        return NULL;
    uint32_t hash = (cp * 2654435761u) ^ ((uint32_t)px * 40503u);
    for (int probe = 0; probe < GLYPHS; probe++) {
        glyph_rec *g = &glyphs[(hash + (uint32_t)probe) % GLYPHS];
        if (g->used && g->cp == cp && g->px == px)
            return g;
        if (g->used)
            continue;
        int index = stbtt_FindGlyphIndex(&font, (int)cp);
        if (!index && cp != ' ')
            return NULL;
        float k = stbtt_ScaleForMappingEmToPixels(&font, (float)px);
        int x0, y0, x1, y1, adv, lsb;
        stbtt_GetGlyphBitmapBox(&font, index, k, k, &x0, &y0, &x1, &y1);
        stbtt_GetGlyphHMetrics(&font, index, &adv, &lsb);
        int w = x1 - x0, h = y1 - y0;
        if (w < 0 || h < 0 || w > 512 || h > 512)
            w = h = 0;
        if (shelf_x + w + 2 > ATLAS) {
            shelf_x = 0;
            shelf_y += shelf_h + 2;
            shelf_h = 0;
        }
        if (shelf_y + h + 2 > ATLAS)
            return NULL; // full until the next frame (gfx_begin starts it again)
        if (w && h) {
            stbtt_MakeGlyphBitmap(&font, glyph_tmp, w, h, w, k, k, index);
            uint32_t *dst = (uint32_t *)atlas->img.mem;
            for (int y = 0; y < h; y++) {
                uint32_t *row = dst + (size_t)(shelf_y + y) * atlas->img.pitch + shelf_x;
                for (int x = 0; x < w; x++)
                    row[x] = 0x00FFFFFFu | (uint32_t)glyph_tmp[y * w + x] << 24;
            }
        }
        g->used = 1;
        g->cp = cp;
        g->px = (uint16_t)px;
        g->x = (int16_t)shelf_x;
        g->y = (int16_t)shelf_y;
        g->w = (int16_t)w;
        g->h = (int16_t)h;
        g->left = (int16_t)x0;
        g->top = (int16_t)-y0;
        g->advance = (float)adv * k;
        shelf_x += w + 2;
        if (h > shelf_h)
            shelf_h = h;
        glyph_count++;
        return g;
    }
    return NULL;
}

static uint32_t next_cp(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = *p++;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (more)
        c &= 0x3F >> more;
    while (more-- && (*p & 0xC0) == 0x80)
        c = (c << 6) | (*p++ & 0x3F);
    *s = (const char *)p;
    return c;
}

static void text_run(float x, float baseline, uint32_t color, float size, const char *text, int draw, float *width)
{
    float to_pixels = scale;
    int px = (int)(size * to_pixels + 0.5f);
    if (px < 4)
        px = 4;
    float k = size / (float)px; // pixels to layout
    float pen = x;
    while (text && *text) {
        uint32_t cp = next_cp(&text);
        if (cp == '\n')
            continue;
        const glyph_rec *g = glyph(cp, px);
        if (!g)
            g = glyph('?', px);
        if (!g)
            continue;
        if (draw && g->w > 0 && g->h > 0)
            gfx_draw_part(atlas, pen + (float)g->left * k, baseline - (float)g->top * k, (float)g->w * k, (float)g->h * k,
                          (float)g->x / ATLAS, (float)g->y / ATLAS, (float)(g->x + g->w) / ATLAS,
                          (float)(g->y + g->h) / ATLAS, color);
        pen += g->advance * k;
    }
    if (width)
        *width = pen - x;
}

void gfx_text(float x, float baseline, uint32_t color, float size, const char *text)
{
    if (drawing)
        text_run(x, baseline, color, size, text, 1, NULL);
}

float gfx_text_width(float size, const char *text)
{
    float w = 0;
    text_run(0, 0, 0, size, text, 0, &w);
    return w;
}

// ── Frames ──────────────────────────────────────────────────────────────────────────────────────────────────────────

static void layout(gfx_screen_t screen)
{
    if (screen == GFX_TV) {
        layout_w = 1280;
        layout_h = 720;
    } else {
        layout_w = 960;
        layout_h = 544;
    }
    float sx = (float)VIDEO_W / layout_w, sy = (float)VIDEO_H / layout_h;
    scale = sx < sy ? sx : sy;
    off_x = ((float)VIDEO_W - layout_w * scale) * 0.5f;
    off_y = ((float)VIDEO_H - layout_h * scale) * 0.5f;
}

int gfx_init(void)
{
    uint32_t one = 0xFFFFFFFFu;
    white = calloc(1, sizeof *white);
    if (!white || gpu_image_create(&white->img, 64, 1) != 0) {
        snprintf(error_text, sizeof error_text, "no GPU memory");
        return 0;
    }
    for (int i = 0; i < 64; i++)
        ((uint32_t *)white->img.mem)[i] = one;
    atlas = gfx_texture_new(ATLAS, ATLAS, NULL);
    glyph_tmp = malloc(512 * 512);
    if (!atlas || !glyph_tmp) {
        snprintf(error_text, sizeof error_text, "no memory for the text");
        return 0;
    }
    font_ok = stbtt_InitFont(&font, font_regular, stbtt_GetFontOffsetForIndex(font_regular, 0)) != 0;
    if (!font_ok)
        app_log("gfx: the font can't be read (%d bytes)", (int)(font_regular_end - font_regular));
    layout(GFX_DRC);
    return 1;
}

void gfx_shutdown(void) {}

void gfx_begin(void)
{
    if (glyph_count > GLYPHS * 3 / 4 || shelf_y > ATLAS * 7 / 8)
        atlas_reset();
    gpu_begin_frame();
    in_frame = 1;
    batch_tex = NULL;
    batch_count = 0;
}

void gfx_screen(gfx_screen_t screen, uint32_t clear, int *w, int *h)
{
    current = screen;
    layout(screen);
    drawing = in_frame && screen == shown;
    if (drawing) {
        gpu_target(gpu_screen());
        gpu_clear((uint8_t)clear, (uint8_t)(clear >> 8), (uint8_t)(clear >> 16), 255);
    }
    batch_tex = NULL;
    batch_count = 0;
    if (w)
        *w = (int)layout_w;
    if (h)
        *h = (int)layout_h;
}

void gfx_screen_done(void)
{
    gfx_flush();
    drawing = 0;
}

void gfx_end(void)
{
    gfx_flush();
    drawing = 0;
    in_frame = 0;
    app_stage = "flip";
    gpu_end_frame();
    app_frame_done();
    // The GPU is done with the frame: what was freed during it can go.
    while (to_free) {
        gfx_texture *t = to_free;
        to_free = t->next_free;
        if (!t->foreign)
            gpu_image_free(&t->img);
        free(t);
    }
}

// The layout's scale onto the screen (pixels per layout pixel) and where it starts, for drawing straight onto it.
void gfx_layout_transform(float *k, float *x, float *y)
{
    if (k)
        *k = scale;
    if (x)
        *x = off_x;
    if (y)
        *y = off_y;
}
