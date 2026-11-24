// See gs_run.h. The GS's ways on a GPU with shaders: textured colors modulate with 128 as 1.0 (the pixel shader
// scales by 1/128 and the color target clamps), untextured colors are as they are with alpha at 128 = 1.0; lines,
// points and sprites become triangles here.
#include "gs_run.h"

#include <string.h>

#include "log.h"

int gs_run_init(GsRun *run, const ps4viz_target_t *targets, uint32_t count)
{
    memset(run, 0, sizeof *run);
    if (count > GS_MAX_TARGETS)
        count = GS_MAX_TARGETS;
    for (uint32_t i = 0; i < count; i++) {
        if (gpu_image_create(&run->targets[i], targets[i].width, targets[i].height) != 0)
            return -1;
        app_log("gs: target %u: %ux%u", i, targets[i].width, targets[i].height);
    }
    run->target_count = count;
    return 0;
}

static inline void put(GpuVertex *d, float x, float y, float u, float v, const uint8_t *rgba)
{
    d->x = x;
    d->y = y;
    d->u = u;
    d->v = v;
    memcpy(d->rgba, rgba, 4);
}

static void quad(GpuVertex *d, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
                 const uint8_t *c)
{
    put(d + 0, x0, y0, u0, v0, c);
    put(d + 1, x1, y0, u1, v0, c);
    put(d + 2, x0, y1, u0, v1, c);
    put(d + 3, x1, y0, u1, v0, c);
    put(d + 4, x1, y1, u1, v1, c);
    put(d + 5, x0, y1, u0, v1, c);
}

// A one-pixel line as a thin quad across its direction.
static void line(GpuVertex *d, const ps4viz_vertex_t *a, const ps4viz_vertex_t *b)
{
    float dx = b->x - a->x, dy = b->y - a->y;
    float len = __builtin_sqrtf(dx * dx + dy * dy);
    float nx = 0, ny = 0.5f;
    if (len > 1e-4f) {
        nx = -dy / len * 0.5f;
        ny = dx / len * 0.5f;
    }
    const uint8_t *ca = &a->r, *cb = &b->r;
    put(d + 0, a->x + nx, a->y + ny, 0, 0, ca);
    put(d + 1, b->x + nx, b->y + ny, 0, 0, cb);
    put(d + 2, a->x - nx, a->y - ny, 0, 0, ca);
    put(d + 3, b->x + nx, b->y + ny, 0, 0, cb);
    put(d + 4, b->x - nx, b->y - ny, 0, 0, cb);
    put(d + 5, a->x - nx, a->y - ny, 0, 0, ca);
}

void gs_run_frame(GsRun *run, const ps4viz_frame_t *frame, GpuImage *screen, GpuImage *previous)
{
    GpuImage *current = NULL;
    // Pictures drawn since the last barrier (bit 0 the screen, then the targets): read as a source only after one.
    uint32_t dirty = 0;
    for (uint32_t part = 0; part < frame->part_count; part++) {
        const ps4viz_part_t *list = &frame->parts[part];
        for (uint32_t o = 0; o < list->op_count; o++) {
            const ps4viz_op_t *op = &list->ops[o];
            if (op->kind == PS4VIZ_OP_DRAW && op->count == 0)
                continue;
            GpuImage *target = screen;
            uint32_t target_bit = 1;
            if (op->target != PS4VIZ_SCREEN) {
                uint32_t i = op->target - PS4VIZ_FIRST_TARGET;
                if (op->target < PS4VIZ_FIRST_TARGET || i >= run->target_count)
                    continue;
                target = &run->targets[i];
                target_bit = 2u << i;
            }
            const GpuImage *tex = NULL;
            if (op->kind == PS4VIZ_OP_DRAW) {
                uint32_t tex_bit = 0;
                if (op->source == PS4VIZ_PREVIOUS) {
                    tex = previous;
                } else if (op->source == PS4VIZ_SCREEN) {
                    tex = screen;
                    tex_bit = 1;
                } else if (op->source != PS4VIZ_NO_SOURCE && op->source >= PS4VIZ_FIRST_TARGET &&
                           op->source - PS4VIZ_FIRST_TARGET < run->target_count) {
                    tex = &run->targets[op->source - PS4VIZ_FIRST_TARGET];
                    tex_bit = 2u << (op->source - PS4VIZ_FIRST_TARGET);
                }
                if (tex == target)
                    continue; // a picture is not read while it is drawn into
                if (tex_bit & dirty) {
                    gpu_barrier();
                    dirty = 0;
                }
            }
            if (target != current) {
                gpu_target(target);
                current = target;
            }
            dirty |= target_bit;
            if (op->kind == PS4VIZ_OP_CLEAR) {
                gpu_clear(op->r, op->g, op->b, 255);
                continue;
            }
            const ps4viz_vertex_t *src = list->vertices + op->first;
            uint32_t n = op->count, out, first;
            GpuVertex *v;
            switch (op->prim) {
            case PS4VIZ_PRIM_LINES:
                n &= ~1u;
                out = n / 2 * 6;
                if (!out || !(v = gpu_vertices(out, &first)))
                    break;
                for (uint32_t i = 0; i < n; i += 2)
                    line(v + i / 2 * 6, &src[i], &src[i + 1]);
                gpu_draw(NULL, (int)op->blend, 1.0f / 255, 1.0f / 128, first, out);
                break;
            case PS4VIZ_PRIM_POINTS:
                out = n * 6;
                if (!out || !(v = gpu_vertices(out, &first)))
                    break;
                for (uint32_t i = 0; i < n; i++)
                    quad(v + i * 6, src[i].x, src[i].y, src[i].x + 1, src[i].y + 1, 0, 0, 0, 0, &src[i].r);
                gpu_draw(NULL, (int)op->blend, 1.0f / 255, 1.0f / 128, first, out);
                break;
            case PS4VIZ_PRIM_SPRITES:
                n &= ~1u;
                out = n / 2 * 6;
                if (!tex || !out || !(v = gpu_vertices(out, &first)))
                    break;
                for (uint32_t i = 0; i < n; i += 2) {
                    const ps4viz_vertex_t *a = &src[i], *b = &src[i + 1];
                    quad(v + i / 2 * 6, a->x, a->y, b->x, b->y, a->u, a->v, b->u, b->v, &b->r);
                }
                gpu_draw(tex, (int)op->blend, 1.0f / 128, 1.0f / 128, first, out);
                break;
            default:
                out = n - n % 3;
                if (!out || !(v = gpu_vertices(out, &first)))
                    break;
                // ps4viz_vertex_t is laid out as GpuVertex (proviz::gs::Vertex).
                memcpy(v, src, out * sizeof(GpuVertex));
                if (tex)
                    gpu_draw(tex, (int)op->blend, 1.0f / 128, 1.0f / 128, first, out);
                else
                    gpu_draw(NULL, (int)op->blend, 1.0f / 255, 1.0f / 128, first, out);
                break;
            }
        }
    }
}
