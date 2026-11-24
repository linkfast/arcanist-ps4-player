// What a QR code read by the camera means for this app, with the rules of ULTIMATE for Android (`ArcanistLinks`):
// - arcanist://connect?url=<address>&name=<name>: Arcanist's My devices → Connect by address.
// - <public URL>/admin/join#ABCD-EFGH-JKLM: an invitation (the address is what comes before /admin/join, path kept).
// - a bare http(s) address: a server's address.
// - arcanist://p2p?…: a P2P invitation, which a Vita can't use (no P2P network here).
#ifndef LINKS_H
#define LINKS_H
#include <stddef.h>

typedef enum { LINK_NONE, LINK_CONNECT, LINK_INVITATION, LINK_ADDRESS, LINK_P2P } link_kind_t;

typedef struct {
    link_kind_t kind;
    char url[256];  // the server's address, no trailing slash
    char name[64];  // what the connect link calls it, if it says
    char code[72];  // an invitation's code, as ABCD-EFGH-JKLM
} link_t;

link_kind_t link_parse(const char *text, link_t *out);

#endif
