// Album and track pictures from the server (/rest/v1/artwork/{id}?size=…, public): downloaded on a thread of their
// own, the most recently asked first, made into textures on the drawing loop's side and kept while they are used.
#ifndef ARTWORK_H
#define ARTWORK_H
#include "gfx.h"

void art_init(void);
// Once a frame, after ui_begin_frame (the GPU done with the last frame): turns what came into pictures, drops old ones.
void art_frame(void);
// The picture `id` at `size` (64, 128, 256, 512): NULL while it comes (asked now) or when there is none.
gfx_texture *art_get(const char *id, int size);
// Forgets every picture (signing out).
void art_clear(void);

#endif
