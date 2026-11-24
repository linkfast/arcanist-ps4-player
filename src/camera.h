// No QR scanning on the PS4 (no camera here): the sign-in's scanner screen is never opened; these
// stand-ins keep its code (shared with the Vita player) compiling.
#ifndef ARCANIST_CAMERA_H
#define ARCANIST_CAMERA_H
#include "gfx.h"

#define CAMERA_W 640
#define CAMERA_H 480

typedef enum { CAMERA_BACK = 1, CAMERA_FRONT = 0 } camera_side_t;

static inline int camera_open(camera_side_t side) { (void)side; return 0; }
static inline void camera_close(void) {}
static inline int camera_is_open(void) { return 0; }
static inline camera_side_t camera_side(void) { return CAMERA_BACK; }
static inline int camera_update(void) { return 0; }
static inline gfx_texture *camera_texture(void) { return 0; }
static inline const char *qrscan_poll(void) { return 0; }
static inline void qrscan_inject(const char *text) { (void)text; }
static inline void camera_stats(unsigned *frames, unsigned *decoded, unsigned *seen, unsigned *mean, int *read_result)
{
    *frames = *decoded = *seen = *mean = 0;
    *read_result = 0;
}

#endif
