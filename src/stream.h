// A track's audio as it downloads: curl fills memory on a thread of its own, the decoder reads it by position and waits
// for what hasn't arrived yet. Kept whole while it plays, so seeking back costs nothing.
#ifndef STREAM_H
#define STREAM_H
#include <stddef.h>

typedef struct stream stream_t;

// Starts downloading `url`. At most `limit` bytes are kept: past them it fails ("too big").
stream_t *stream_open(const char *url, size_t limit);
// Stops the download (if it still runs) and frees everything.
void stream_close(stream_t *s);
// Copies up to `n` bytes from `pos`, waiting for them; fewer only at the end (or when it failed or was cancelled).
size_t stream_read(stream_t *s, size_t pos, void *out, size_t n);
// Bytes so far; the whole size once known (Content-Length; 0 unknown).
size_t stream_received(stream_t *s);
size_t stream_total(stream_t *s);
// 1 downloaded whole, -1 failed (the HTTP status in *status, curl's words in err), 0 still downloading.
int stream_state(stream_t *s, long *status, char *err, size_t errlen);
// Wakes readers waiting in stream_read, which return what they have (the player skipping or seeking).
void stream_cancel(stream_t *s);

#endif
