// What the C program calls in PRO'VIZ (rust/ps4viz).
#pragma once
#include <stdint.h>

typedef struct {
    uint32_t frames, beats;
    float bass, mid, treble, level, energy, spectrum, period;
    uint32_t analysis_us, worst_frame_us;
} Ps4vizSelfTest;

void ps4viz_self_test(Ps4vizSelfTest *out);

// The show: LinkFast PRO'VIZ (Pulse or U4 EX) as a GS list (proviz::gs): steps that clear or draw into the screen or
// the show's own pictures. It listens to the music playing (ps4viz_viz_listen), or to a demo signal.
typedef struct ps4viz_viz ps4viz_viz_t;

#define PS4VIZ_SHOW_PULSE 0
#define PS4VIZ_SHOW_U4EX 1

// Targets and sources (proviz::gs): the screen, the last frame shown (source only), then the show's own pictures.
#define PS4VIZ_SCREEN 0
#define PS4VIZ_PREVIOUS 1
#define PS4VIZ_FIRST_TARGET 2
#define PS4VIZ_NO_SOURCE 0xFFFFFFFFu

#define PS4VIZ_OP_CLEAR 0
#define PS4VIZ_OP_DRAW 1
#define PS4VIZ_PRIM_TRIANGLES 0
#define PS4VIZ_PRIM_LINES 1
#define PS4VIZ_PRIM_POINTS 2
// Two vertices: an upright rectangle between their corners, textured, in the second one's color.
#define PS4VIZ_PRIM_SPRITES 3
// Blends (the GS's (A - B) * C + D): replace, Cs + Cd, (Cs - Cd) * As + Cd, Cd - Cs.
#define PS4VIZ_BLEND_OPAQUE 0
#define PS4VIZ_BLEND_ADD 1
#define PS4VIZ_BLEND_ALPHA 2
#define PS4VIZ_BLEND_SUBTRACT 3

// A corner (proviz::gs::Vertex): pixels in the target, pixels in the source (textured draws), color. Untextured: the
// color as it is. Textured: modulating the source's, 128 = 1.0.
typedef struct {
    float x, y, u, v;
    uint8_t r, g, b, a;
} ps4viz_vertex_t;

// One step (proviz::gs::Op).
typedef struct {
    uint32_t kind, target, source, blend, prim, first, count;
    uint8_t r, g, b, a; // OP_CLEAR's color
} ps4viz_op_t;

typedef struct {
    uint32_t width, height;
} ps4viz_target_t;

// A list of steps; a frame is several, run in order (the show's lists as they are, without joining them).
typedef struct {
    const ps4viz_op_t *ops;
    uint32_t op_count;
    const ps4viz_vertex_t *vertices;
    uint32_t vertex_count;
} ps4viz_part_t;

typedef struct {
    const ps4viz_part_t *parts;
    uint32_t part_count;
    uint32_t vertex_count;
} ps4viz_frame_t;

// A show for a screen width x height pixels, shown at `aspect`: PS4VIZ_SHOW_*, and U4 EX's scene to stay
// on (0..7) or -1 for its rotation.
ps4viz_viz_t *ps4viz_viz_new(float width, float height, float aspect, uint32_t seed, uint32_t show, int32_t scene);

// The show's own pictures: *count of them, ids from PS4VIZ_FIRST_TARGET in this order. Asked once, before the first frame.
const ps4viz_target_t *ps4viz_viz_targets(const ps4viz_viz_t *viz, uint32_t *count);

// The next frame, dt seconds after the last; valid until the next call.
void ps4viz_viz_frame(ps4viz_viz_t *viz, float dt, ps4viz_frame_t *out);

// What the next frame listens to: `count` mono samples (the last 1024 used, oldest first), the music as it is heard;
// NULL for the demo signal. Call before each ps4viz_viz_frame.
#define PS4VIZ_WINDOW 1024
void ps4viz_viz_listen(ps4viz_viz_t *viz, const float *samples, uint32_t count);

// What is on screen (Pulse's look or U4 EX's scene), for the console.
const char *ps4viz_viz_name(const ps4viz_viz_t *viz);

// Frees a show made by ps4viz_viz_new.
void ps4viz_viz_free(ps4viz_viz_t *viz);

