// Finding the Arcanist servers on the local network the way DLNA does (SSDP): an M-SEARCH for media servers sent to
// 239.255.255.250:1900, then each answer's device description, kept when it says it is an Arcanist (`modelName` or
// `manufacturer` "Arcanist", as ULTIMATE for Desktop tells them apart); its API is at the description's own origin.
// It runs on a thread of its own, apart from the sign-in's work, so typing an address never waits for it.
#ifndef DISCOVER_H
#define DISCOVER_H

#define DISCOVER_MAX 8

typedef struct {
    char name[64];     // friendlyName
    char version[48];  // modelNumber
    char base[256];    // http://host:port, the API's
    char udn[96];
} discovered_t;

// Starts a search (about four seconds). False while one runs.
int discover_start(void);
int discover_running(void);
// Ends a search early (its answers so far are kept) and waits for it to end.
void discover_stop(void);
// The last finished search's servers. `searched` says whether any search has finished yet.
int discover_results(discovered_t *out, int max, int *searched);
#ifdef SIGNIN_TOUR
// The tour's made-up servers.
void discover_fake(const discovered_t *list, int count);
#endif

#endif
