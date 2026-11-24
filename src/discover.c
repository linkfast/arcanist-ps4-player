#include "discover.h"
#include "clock.h"
#include <stddef.h>
#include <stdint.h>
#include <orbis/Net.h>
#include <orbis/NetCtl.h>
#include <orbis/libkernel.h>

#include <sys/stat.h>

#include "log.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "net.h"

#define SSDP_ADDRESS "239.255.255.250"
#define SSDP_PORT 1900
// How long answers are awaited after the last M-SEARCH (servers wait up to MX seconds before answering).
#define LISTEN_US 3500000ull
#define MAX_LOCATIONS 24
// A device description comes from the LAN: a device that takes longer isn't worth the wait.
#define DESCRIPTION_S 3L

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int running;
static int finished_once;
static discovered_t results[DISCOVER_MAX];
static int result_count;

// <tag>value</tag> from a description (no namespace prefixes in practice), trimmed.
static void tag(const char *xml, const char *name, char *out, size_t size)
{
    char open[48], close[48];
    snprintf(open, sizeof open, "<%s>", name);
    snprintf(close, sizeof close, "</%s>", name);
    out[0] = 0;
    const char *a = strstr(xml, open);
    if (!a)
        return;
    a += strlen(open);
    const char *b = strstr(a, close);
    if (!b)
        return;
    while (a < b && (*a == ' ' || *a == '\n' || *a == '\r' || *a == '\t'))
        a++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\n' || b[-1] == '\r' || b[-1] == '\t'))
        b--;
    size_t n = (size_t)(b - a) < size - 1 ? (size_t)(b - a) : size - 1;
    memcpy(out, a, n);
    out[n] = 0;
}

// A header of an SSDP answer ("LOCATION:", "ST:").
static int header_of(const char *answer, const char *name, char *out, size_t size)
{
    size_t len = strlen(name);
    for (const char *line = answer; line && *line;) {
        if (!strncasecmp(line, name, len)) {
            const char *v = line + len;
            while (*v == ' ')
                v++;
            size_t n = strcspn(v, "\r\n");
            if (n == 0 || n >= size)
                return 0;
            memcpy(out, v, n);
            out[n] = 0;
            return 1;
        }
        line = strchr(line, '\n');
        if (line)
            line++;
    }
    return 0;
}

// http://host:port/path → http://host:port
static void origin(const char *url, char *out, size_t size)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t n = (size_t)(strcspn(p, "/") + (p - url));
    if (n >= size)
        n = size - 1;
    memcpy(out, url, n);
    out[n] = 0;
}

// What the last search did, in APP_DIR/discover.log: this console's address, what was sent, who answered.
static FILE *trace;
static volatile int stopping;

static uint64_t now_us(void) { return clock_us(); }

static void note(const char *fmt, const char *a, int b)
{
    if (trace) {
        fprintf(trace, fmt, a, b);
        fputc('\n', trace);
    }
}

static void *search(void *unused)
{
    (void)unused;
    char locations[MAX_LOCATIONS][256];
    int location_count = 0;
    mkdir(APP_DIR, 0777);
    trace = fopen(APP_DIR "/discover.log", "w");

    // libSceNet's UDP socket: the M-SEARCH to SSDP's group, answers read with a short timeout. Bound to any address on
    // an ephemeral port (unicast answers come back to it).
    typedef struct {
        uint8_t len, family;
        uint16_t port;
        uint32_t addr;
        uint8_t zero[8];
    } sin_t;
    int s = sceNetSocket("arcanist ssdp", ORBIS_NET_AF_INET, ORBIS_NET_SOCK_DGRAM, 0);
    note("socket %s%d", "", s);
    if (s >= 0) {
        sin_t me;
        memset(&me, 0, sizeof me);
        me.len = sizeof me;
        me.family = ORBIS_NET_AF_INET;
        note("bind %s%d", "", sceNetBind(s, (const OrbisNetSockaddr *)&me, sizeof me));
        int ttl = 2;
        sceNetSetsockopt(s, 0 /* IPPROTO_IP */, 10 /* IP_MULTICAST_TTL */, &ttl, sizeof ttl);
        int wait_us = 100000;
        sceNetSetsockopt(s, 0xFFFF /* SOL_SOCKET */, 0x1006 /* SO_RCVTIMEO */, &wait_us, sizeof wait_us);
        sin_t to;
        memset(&to, 0, sizeof to);
        to.len = sizeof to;
        to.family = ORBIS_NET_AF_INET;
        to.port = sceNetHtons(SSDP_PORT);
        sceNetInetPton(ORBIS_NET_AF_INET, SSDP_ADDRESS, &to.addr);
        // Media servers (Arcanist is one), twice: UDP gets lost on busy networks.
        static const char *const targets[] = { "urn:schemas-upnp-org:device:MediaServer:1",
                                               "urn:schemas-upnp-org:device:MediaServer:1" };
        for (unsigned i = 0; i < sizeof targets / sizeof targets[0]; i++) {
            char msg[256];
            int n = snprintf(msg, sizeof msg,
                             "M-SEARCH * HTTP/1.1\r\nHOST: " SSDP_ADDRESS ":1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: %s\r\n\r\n",
                             targets[i]);
            int r = sceNetSendto(s, msg, (size_t)n, 0, (const OrbisNetSockaddr *)&to, sizeof to);
            note("M-SEARCH %s: %d", targets[i], r);
            sceKernelUsleep(120000);
        }
        uint64_t until = now_us() + LISTEN_US;
        char answer[1536];
        int answers = 0;
        while (now_us() < until && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE)) {
            sin_t from;
            OrbisNetSocklen_t fromlen = sizeof from;
            int n = sceNetRecvfrom(s, answer, sizeof answer - 1, 0, (OrbisNetSockaddr *)&from, &fromlen);
            if (n <= 0)
                continue;
            answers++;
            answer[n] = 0;
            char loc[256], st[128];
            if (!header_of(answer, "LOCATION:", loc, sizeof loc))
                continue;
            // Some devices answer every search with all they are: only media servers can be an Arcanist.
            if (header_of(answer, "ST:", st, sizeof st) && !strstr(st, "MediaServer"))
                continue;
            int seen = 0;
            for (int i = 0; i < location_count; i++)
                seen |= !strcmp(locations[i], loc);
            if (!seen && location_count < MAX_LOCATIONS) {
                snprintf(locations[location_count++], sizeof locations[0], "%s", loc);
                note("answer %s", loc, 0);
            }
        }
        note("answers received %s%d", "", answers);
        sceNetSocketClose(s);
    } else {
        app_printf("discover: no socket (0x%08X)\n", (unsigned)s);
    }

    // Each device's description: is it an Arcanist?
    discovered_t found[DISCOVER_MAX];
    int count = 0;
    for (int i = 0; i < location_count && count < DISCOVER_MAX && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE); i++) {
        http_response_t r;
        int got = http_request_within("GET", locations[i], NULL, NULL, DESCRIPTION_S, &r);
        note("description %s: %d", locations[i], got ? (int)r.status : -1);
        if (!got || r.status != 200) {
            http_free(&r);
            continue;
        }
        char model[64], maker[64];
        tag(r.body, "modelName", model, sizeof model);
        tag(r.body, "manufacturer", maker, sizeof maker);
        if (!strcasecmp(model, "Arcanist") || !strcasecmp(maker, "Arcanist")) {
            discovered_t *d = &found[count];
            memset(d, 0, sizeof *d);
            tag(r.body, "friendlyName", d->name, sizeof d->name);
            tag(r.body, "modelNumber", d->version, sizeof d->version);
            tag(r.body, "UDN", d->udn, sizeof d->udn);
            origin(locations[i], d->base, sizeof d->base);
            if (!d->name[0])
                snprintf(d->name, sizeof d->name, "Arcanist");
            // The same server answering on two addresses counts once.
            int dup = 0;
            for (int k = 0; k < count; k++)
                dup |= (d->udn[0] && !strcmp(found[k].udn, d->udn)) || !strcmp(found[k].base, d->base);
            if (!dup)
                count++;
        }
        http_free(&r);
    }
    app_printf("discover: %d answers, %d Arcanist\n", location_count, count);
    note("arcanist %s%d", "", count);
    if (trace)
        fclose(trace);
    trace = NULL;

    pthread_mutex_lock(&lock);
    memcpy(results, found, sizeof found);
    result_count = count;
    finished_once = 1;
    pthread_mutex_unlock(&lock);
    __atomic_store_n(&running, 0, __ATOMIC_RELEASE);
    return NULL;
}

int discover_start(void)
{
    if (__atomic_load_n(&running, __ATOMIC_ACQUIRE))
        return 0;
    running = 1;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 512 * 1024);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    int ok = pthread_create(&t, &attr, search, NULL) == 0;
    pthread_attr_destroy(&attr);
    if (!ok)
        running = 0;
    return ok;
}

int discover_running(void)
{
    return __atomic_load_n(&running, __ATOMIC_ACQUIRE);
}

int discover_results(discovered_t *out, int max, int *searched)
{
    pthread_mutex_lock(&lock);
    int n = result_count < max ? result_count : max;
    memcpy(out, results, (size_t)n * sizeof *out);
    if (searched)
        *searched = finished_once;
    pthread_mutex_unlock(&lock);
    return n;
}

#ifdef SIGNIN_TOUR
void discover_fake(const discovered_t *list, int count)
{
    pthread_mutex_lock(&lock);
    result_count = count < DISCOVER_MAX ? count : DISCOVER_MAX;
    memcpy(results, list, (size_t)result_count * sizeof *list);
    finished_once = 1;
    pthread_mutex_unlock(&lock);
}
#endif

void discover_stop(void)
{
    if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE))
        return;
    __atomic_store_n(&stopping, 1, __ATOMIC_RELEASE);
    for (int i = 0; i < 300 && __atomic_load_n(&running, __ATOMIC_ACQUIRE); i++)
        sceKernelUsleep(10000);
    __atomic_store_n(&stopping, 0, __ATOMIC_RELEASE);
}
