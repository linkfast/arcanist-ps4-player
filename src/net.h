// The network: HTTP/1.1 over the system's sockets (libSceNet), written here (no curl on the PS4). http:// only for now:
// the Arcanist servers on the LAN; HTTPS waits for a TLS library (docs/feasibility.md).
// Requests block: call them from a worker (src/job.h), never from the drawing loop.
#ifndef NET_H
#define NET_H
#include <stddef.h>

// Starts the network modules. False when the network can't start.
int net_init(void);

typedef struct {
    long status;      // HTTP status; 0 when nothing came back
    char *body;       // the answer, NUL-terminated (may be empty); free with http_free
    size_t length;
    char error[160];  // why nothing came back
} http_response_t;

// `method` "GET"/"POST"…; `json` the body (NULL for none); `bearer` an access token (NULL for none). False only when no
// answer came back at all (unreachable, timeout); an HTTP error is a true with its status.
int http_request(const char *method, const char *url, const char *json, const char *bearer, http_response_t *out);
// The same, given up after `seconds` (a device description on the LAN: a few).
int http_request_within(const char *method, const char *url, const char *json, const char *bearer, long seconds, http_response_t *out);
void http_free(http_response_t *r);

// A request whose answer goes somewhere as it arrives (a download): each header line (without its CR LF) to
// `on_header`, the body's bytes to `on_data` (returning fewer than given stops it), `cancelled` asked now and then.
// Redirects are followed (each new status line reaches on_header). Any callback may be NULL.
typedef struct {
    void (*on_header)(const char *line, size_t len, void *user);
    size_t (*on_data)(const void *data, size_t len, void *user);
    int (*cancelled)(void *user);
    void *user;
} net_sink_t;

// `headers`: more header lines (NULL-terminated array, or NULL). `idle_seconds`: given up when nothing arrives for
// this long. True when the whole answer came (any status, in *status); false with the reason in `err`.
int net_fetch(const char *method, const char *url, const char *const *headers, const char *body, size_t body_len,
              long idle_seconds, const net_sink_t *sink, long *status, char *err, size_t errlen);

#endif
