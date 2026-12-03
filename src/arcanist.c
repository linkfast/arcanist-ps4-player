#include "arcanist.h"

#include <pthread.h>
#include <sys/stat.h>
#include "autotest.h"
#include "log.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../third_party/cjson/cJSON.h"
#include "net.h"

#define DEFAULT_PORT "8484"
#define SESSION_DIR APP_DIR
#define SESSION_FILE SESSION_DIR "/session.json"

static void copy(char *dst, size_t size, const char *src)
{
    snprintf(dst, size, "%s", src ? src : "");
}

static const char *str(cJSON *o, const char *key)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

// An object of string members: key, value, key, value… NULL-terminated.
static cJSON *pairs(const char *key, ...)
{
    cJSON *o = cJSON_CreateObject();
    va_list ap;
    va_start(ap, key);
    for (const char *k = key; k; k = va_arg(ap, const char *)) {
        const char *v = va_arg(ap, const char *);
        cJSON_AddStringToObject(o, k, v ? v : "");
    }
    va_end(ap);
    return o;
}

void arc_normalize(const char *typed, char *base, size_t size)
{
    while (*typed == ' ')
        typed++;
    char tmp[256];
    copy(tmp, sizeof tmp, typed);
    size_t n = strlen(tmp);
    while (n && (tmp[n - 1] == '/' || tmp[n - 1] == ' '))
        tmp[--n] = 0;
    const char *scheme = strstr(tmp, "://");
    if (scheme) {
        copy(base, size, tmp);
        return;
    }
    // No scheme: the LAN, plain HTTP, Arcanist's own port unless one is given.
    const char *host_end = strchr(tmp, '/');
    const char *colon = strchr(tmp, ':');
    int has_port = colon && (!host_end || colon < host_end);
    if (has_port)
        snprintf(base, size, "http://%s", tmp);
    else if (host_end)
        snprintf(base, size, "http://%.*s:" DEFAULT_PORT "%s", (int)(host_end - tmp), tmp, host_end);
    else
        snprintf(base, size, "http://%s:" DEFAULT_PORT, tmp);
}

// A call: `path` under the server, a JSON body or none. *answer gets the parsed body (object), or NULL.
static arc_result_t call(const char *base, const char *method, const char *path, cJSON *body, const char *bearer, long *status,
                         cJSON **answer, char *err, size_t errlen)
{
    char url[600];
    snprintf(url, sizeof url, "%s%s", base, path);
    char *text = body ? cJSON_PrintUnformatted(body) : NULL;
    http_response_t r;
    int ok = http_request(method, url, text, bearer, &r);
    free(text);
    *answer = NULL;
    *status = r.status;
    if (!ok) {
        copy(err, errlen, r.error);
        http_free(&r);
        return ARC_UNREACHABLE;
    }
    if (r.length)
        *answer = cJSON_Parse(r.body);
    // What came back, while a script runs (or when it isn't JSON); never the body of a sign-in call, which holds tokens.
    if (autotest_active() || (!*answer && r.length)) {
        int secret = strstr(path, "/auth") != NULL;
        app_printf("arcanist: %s %s: HTTP %ld, %u bytes (%s)%s%.120s", method, path, r.status, (unsigned)r.length, *answer ? "JSON" : "not JSON",
                   secret ? "" : ": ", secret || !r.body ? "" : r.body);
    }
    http_free(&r);
    if (r.status >= 200 && r.status < 300)
        return ARC_OK;
    // problem+json: its `code` says what happened.
    const char *code = *answer ? str(*answer, "code") : NULL;
    if (code)
        copy(err, errlen, code);
    else
        snprintf(err, errlen, "HTTP %ld", r.status);
    if (!code)
        return ARC_ERROR;
    static const struct {
        const char *code;
        arc_result_t result;
    } known[] = {
        { "invalid_credentials", ARC_INVALID_CREDENTIALS },
        { "account_disabled", ARC_DISABLED },
        { "too_many_requests", ARC_THROTTLED },
        { "second_factor_required", ARC_SECOND_FACTOR },
        { "second_factor_setup_required", ARC_SETUP_REQUIRED },
        { "invalid_second_factor", ARC_INVALID_CODE },
        { "second_factor_expired", ARC_CHALLENGE_EXPIRED },
        { "browser_login_pending", ARC_PENDING },
        { "browser_login_slow_down", ARC_SLOW_DOWN },
        { "browser_login_denied", ARC_DENIED },
        { "browser_login_expired", ARC_EXPIRED },
        { "invitation_invalid", ARC_INVITATION_INVALID },
    };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (!strcmp(code, known[i].code))
            return known[i].result;
    return ARC_ERROR;
}

static arc_result_t tokens(cJSON *a, arc_session_t *out, char *err, size_t errlen)
{
    const char *access = a ? str(a, "accessToken") : NULL;
    const char *refresh = a ? str(a, "refreshToken") : NULL;
    if (!access || !refresh) {
        copy(err, errlen, "no tokens in the answer");
        return ARC_ERROR;
    }
    copy(out->access, sizeof out->access, access);
    copy(out->refresh, sizeof out->refresh, refresh);
    cJSON *user = cJSON_GetObjectItemCaseSensitive(a, "user");
    if (cJSON_IsObject(user)) {
        copy(out->user_name, sizeof out->user_name, str(user, "userName"));
        copy(out->display_name, sizeof out->display_name, str(user, "displayName"));
    }
    return ARC_OK;
}

arc_result_t arc_server_info(const char *base, arc_server_t *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    copy(out->base, sizeof out->base, base);
    long status;
    cJSON *a;
    arc_result_t r = call(base, "GET", "/rest/v1/server-info", NULL, NULL, &status, &a, err, errlen);
    if (r == ARC_OK && (!a || !str(a, "version"))) {
        // Something answered, but not an Arcanist.
        copy(err, errlen, "not an Arcanist server");
        r = ARC_ERROR;
    }
    if (r == ARC_OK) {
        copy(out->name, sizeof out->name, str(a, "name"));
        copy(out->version, sizeof out->version, str(a, "version"));
        cJSON *features = cJSON_GetObjectItemCaseSensitive(a, "features");
        cJSON *f;
        cJSON_ArrayForEach(f, features)
        {
            if (!cJSON_IsString(f))
                continue;
            if (!strcmp(f->valuestring, "BROWSER_LOGIN"))
                out->device_login = 1;
            else if (!strcmp(f->valuestring, "SECOND_FACTOR"))
                out->second_factor = 1;
        }
    }
    cJSON_Delete(a);
    return r;
}

// A relative address from the server (no public URL): made absolute with the address in use.
static void absolute(const arc_server_t *s, const char *url, char *out, size_t size)
{
    if (url && url[0] == '/')
        snprintf(out, size, "%s%s", s->base, url);
    else
        copy(out, size, url);
}

arc_result_t arc_device_start(const arc_server_t *s, const char *client, const char *device, arc_device_t *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    cJSON *body = pairs("clientName", client, "deviceName", device, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(s->base, "POST", "/rest/v1/auth/device", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK) {
        if (!a || !str(a, "deviceCode") || !str(a, "userCode")) {
            copy(err, errlen, "no code in the answer");
            r = ARC_ERROR;
        } else {
            copy(out->device_code, sizeof out->device_code, str(a, "deviceCode"));
            copy(out->user_code, sizeof out->user_code, str(a, "userCode"));
            absolute(s, str(a, "verificationUrl"), out->url, sizeof out->url);
            absolute(s, str(a, "verificationUrlComplete"), out->url_complete, sizeof out->url_complete);
            if (!out->url_complete[0])
                copy(out->url_complete, sizeof out->url_complete, out->url);
            cJSON *e = cJSON_GetObjectItemCaseSensitive(a, "expiresInSeconds"), *i = cJSON_GetObjectItemCaseSensitive(a, "intervalSeconds");
            out->expires_in = cJSON_IsNumber(e) ? e->valueint : 600;
            out->interval = cJSON_IsNumber(i) ? i->valueint : 5;
            if (out->interval < 2)
                out->interval = 2;
        }
    }
    cJSON_Delete(a);
    return r;
}

arc_result_t arc_device_poll(const arc_server_t *s, const arc_device_t *d, arc_session_t *out, char *err, size_t errlen)
{
    cJSON *body = pairs("deviceCode", d->device_code, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(s->base, "POST", "/rest/v1/auth/device/token", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK)
        r = tokens(a, out, err, errlen);
    cJSON_Delete(a);
    return r;
}

arc_result_t arc_login(const arc_server_t *s, const char *user, const char *password, const char *device, arc_session_t *out,
                       arc_second_factor_t *factor, char *err, size_t errlen)
{
    memset(factor, 0, sizeof(*factor));
    cJSON *body = pairs("userName", user, "password", password, "deviceName", device, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(s->base, "POST", "/rest/v1/auth/login", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK) {
        r = tokens(a, out, err, errlen);
    } else if ((r == ARC_SECOND_FACTOR || r == ARC_SETUP_REQUIRED) && a) {
        copy(factor->challenge, sizeof factor->challenge, str(a, "challenge"));
        cJSON *methods = cJSON_GetObjectItemCaseSensitive(a, "methods");
        cJSON *m;
        cJSON_ArrayForEach(m, methods)
        {
            const char *v = cJSON_IsString(m) ? m->valuestring : "";
            if (!strcmp(v, "TOTP"))
                factor->methods |= ARC_METHOD_TOTP;
            else if (!strcmp(v, "RECOVERY_CODE"))
                factor->methods |= ARC_METHOD_RECOVERY;
            else if (!strcmp(v, "PASSKEY"))
                factor->methods |= ARC_METHOD_PASSKEY;
        }
    }
    cJSON_Delete(a);
    return r;
}

arc_result_t arc_second_factor(const arc_server_t *s, const char *challenge, const char *code, arc_session_t *out, char *err, size_t errlen)
{
    cJSON *body = pairs("challenge", challenge, "code", code, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(s->base, "POST", "/rest/v1/auth/login/second-factor", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK)
        r = tokens(a, out, err, errlen);
    cJSON_Delete(a);
    return r;
}

arc_result_t arc_totp_setup(const arc_server_t *s, const char *challenge, arc_totp_t *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    cJSON *body = pairs("challenge", challenge, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(s->base, "POST", "/rest/v1/auth/login/setup/totp", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK) {
        if (!a || !str(a, "secret") || !str(a, "uri")) {
            copy(err, errlen, "no secret in the answer");
            r = ARC_ERROR;
        } else {
            copy(out->secret, sizeof out->secret, str(a, "secret"));
            copy(out->uri, sizeof out->uri, str(a, "uri"));
        }
    }
    cJSON_Delete(a);
    return r;
}

arc_result_t arc_totp_confirm(const arc_server_t *s, const char *challenge, const char *code, arc_session_t *out,
                              char codes[ARC_RECOVERY_CODES][32], int *count, char *err, size_t errlen)
{
    *count = 0;
    cJSON *body = pairs("challenge", challenge, "code", code, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(s->base, "POST", "/rest/v1/auth/login/setup/totp/confirm", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK) {
        r = tokens(a, out, err, errlen);
        cJSON *list = cJSON_GetObjectItemCaseSensitive(a, "recoveryCodes");
        cJSON *c;
        cJSON_ArrayForEach(c, list)
        {
            if (*count < ARC_RECOVERY_CODES && cJSON_IsString(c))
                copy(codes[(*count)++], 32, c->valuestring);
        }
    }
    cJSON_Delete(a);
    return r;
}

arc_result_t arc_refresh(const arc_server_t *s, arc_session_t *session, char *err, size_t errlen)
{
    cJSON *body = pairs("refreshToken", session->refresh, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(s->base, "POST", "/rest/v1/auth/refresh", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK)
        r = tokens(a, session, err, errlen);
    else if (r != ARC_UNREACHABLE && status == 401)
        r = ARC_SESSION_ENDED;
    cJSON_Delete(a);
    return r;
}

void arc_logout(const arc_server_t *s, const arc_session_t *session)
{
    cJSON *body = pairs("refreshToken", session->refresh, NULL);
    long status;
    cJSON *a;
    char err[64];
    call(s->base, "POST", "/rest/v1/auth/logout", body, session->access[0] ? session->access : NULL, &status, &a, err, sizeof err);
    cJSON_Delete(body);
    cJSON_Delete(a);
}

arc_result_t arc_invitation_check(const char *base, const char *code, arc_invitation_t *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    cJSON *body = pairs("code", code, NULL);
    long status;
    cJSON *a;
    arc_result_t r = call(base, "POST", "/rest/v1/public/invitations/check", body, NULL, &status, &a, err, errlen);
    cJSON_Delete(body);
    if (r == ARC_OK) {
        copy(out->server_url, sizeof out->server_url, str(a, "serverUrl"));
        copy(out->invited_by, sizeof out->invited_by, str(a, "invitedBy"));
        out->signup_allowed = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(a, "signupAllowed"));
        // Its address without a trailing slash, as the others.
        size_t n = strlen(out->server_url);
        while (n && out->server_url[n - 1] == '/')
            out->server_url[--n] = 0;
        if (!out->server_url[0])
            copy(out->server_url, sizeof out->server_url, base);
    } else if (r != ARC_UNREACHABLE && status == 403) {
        r = ARC_INVITATION_INVALID;
    }
    cJSON_Delete(a);
    return r;
}

// ── Signed in.

static pthread_mutex_t auth_lock = PTHREAD_MUTEX_INITIALIZER;
static arc_server_t auth_server;
static arc_session_t auth_session;
static int auth_ended;

void arc_auth_set(const arc_server_t *s, const arc_session_t *session)
{
    pthread_mutex_lock(&auth_lock);
    auth_server = *s;
    auth_session = *session;
    auth_ended = 0;
    pthread_mutex_unlock(&auth_lock);
}

void arc_auth_clear(void)
{
    pthread_mutex_lock(&auth_lock);
    memset(&auth_session, 0, sizeof auth_session);
    auth_ended = 0;
    pthread_mutex_unlock(&auth_lock);
}

void arc_auth_get(arc_server_t *s, arc_session_t *session)
{
    pthread_mutex_lock(&auth_lock);
    if (s)
        *s = auth_server;
    if (session)
        *session = auth_session;
    pthread_mutex_unlock(&auth_lock);
}

int arc_auth_ended(void)
{
    pthread_mutex_lock(&auth_lock);
    int e = auth_ended;
    pthread_mutex_unlock(&auth_lock);
    return e;
}

arc_result_t arc_auth_reconnect(void)
{
    arc_server_t s;
    arc_session_t me;
    pthread_mutex_lock(&auth_lock);
    s = auth_server;
    me = auth_session;
    pthread_mutex_unlock(&auth_lock);
    char err[160];
    arc_server_t info;
    arc_result_t r = arc_server_info(s.base, &info, err, sizeof err);
    if (r != ARC_OK)
        return ARC_UNREACHABLE;
    r = arc_refresh(&info, &me, err, sizeof err);
    pthread_mutex_lock(&auth_lock);
    if (r == ARC_OK) {
        auth_server = info;
        auth_session = me;
        arc_session_save(info.base, &me);
    } else if (r == ARC_SESSION_ENDED) {
        auth_ended = 1;
    } else {
        r = ARC_UNREACHABLE;
    }
    pthread_mutex_unlock(&auth_lock);
    return r;
}

const char *arc_access_token(char *out, size_t size)
{
    pthread_mutex_lock(&auth_lock);
    copy(out, size, auth_session.access);
    pthread_mutex_unlock(&auth_lock);
    return out;
}

void arc_url(const char *path, char *out, size_t size)
{
    pthread_mutex_lock(&auth_lock);
    if (path && (path[0] == '/' || !strstr(path, "://")))
        snprintf(out, size, "%s%s%s", auth_server.base, path[0] == '/' ? "" : "/", path);
    else
        copy(out, size, path);
    pthread_mutex_unlock(&auth_lock);
}

void arc_escape(const char *text, char *out, size_t size)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p && n + 4 < size; p++) {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            out[n++] = (char)*p;
        } else {
            out[n++] = '%';
            out[n++] = hex[*p >> 4];
            out[n++] = hex[*p & 15];
        }
    }
    out[n] = 0;
}

// The access token expired (it was `used`): refresh once for everybody. True when there is a new one to try.
static int refresh_after(const char *used)
{
    pthread_mutex_lock(&auth_lock);
    int ok = 0;
    if (strcmp(used, auth_session.access) != 0) {
        // Another call refreshed it meanwhile.
        ok = !auth_ended;
    } else if (!auth_ended && auth_session.refresh[0]) {
        arc_session_t s = auth_session;
        char err[160];
        arc_result_t r = arc_refresh(&auth_server, &s, err, sizeof err);
        if (r == ARC_OK) {
            auth_session = s;
            arc_session_save(auth_server.base, &auth_session);
            ok = 1;
        } else if (r == ARC_SESSION_ENDED) {
            app_printf("arcanist: the session ended (%s)\n", err);
            auth_ended = 1;
        } else {
            app_printf("arcanist: refreshing failed (%s)\n", err);
        }
    }
    pthread_mutex_unlock(&auth_lock);
    return ok;
}

// `full`: the whole path on the server.
static arc_result_t authed(const char *method, const char *full, const char *body, void **answer, char *err, size_t errlen)
{
    char base[256], token[2048];
    for (int attempt = 0;; attempt++) {
        pthread_mutex_lock(&auth_lock);
        copy(base, sizeof base, auth_server.base);
        copy(token, sizeof token, auth_session.access);
        pthread_mutex_unlock(&auth_lock);
        cJSON *b = body ? cJSON_Parse(body) : NULL;
        long status = 0;
        cJSON *a = NULL;
        arc_result_t r = call(base, method, full, b, token[0] ? token : NULL, &status, &a, err, errlen);
        cJSON_Delete(b);
        if (r != ARC_UNREACHABLE && status == 401 && attempt == 0 && refresh_after(token)) {
            cJSON_Delete(a);
            continue;
        }
        if (r != ARC_UNREACHABLE && status == 401)
            r = ARC_SESSION_ENDED;
        if (answer)
            *answer = a;
        else
            cJSON_Delete(a);
        return r;
    }
}

arc_result_t arc_api(const char *method, const char *path, const char *body, void **answer, char *err, size_t errlen)
{
    char full[700];
    snprintf(full, sizeof full, "/rest/v1%s", path);
    return authed(method, full, body, answer, err, errlen);
}

arc_result_t arc_star(const char *track_id, int starred, char *err, size_t errlen)
{
    cJSON *q = cJSON_CreateObject();
    cJSON_AddStringToObject(q, "query",
                            "mutation StarTrack($trackId: ID!, $starred: Boolean!) { starTrack(trackId: $trackId, "
                            "starred: $starred) { id starred } }");
    cJSON *v = cJSON_AddObjectToObject(q, "variables");
    cJSON_AddStringToObject(v, "trackId", track_id);
    cJSON_AddBoolToObject(v, "starred", starred);
    char *body = cJSON_PrintUnformatted(q);
    cJSON_Delete(q);
    if (!body)
        return ARC_UNREACHABLE;
    void *answer = NULL;
    arc_result_t r = authed("POST", "/graphql/", body, &answer, err, errlen);
    free(body);
    // GraphQL says 200 with "errors" when it refuses.
    if (r == ARC_OK && cJSON_GetObjectItemCaseSensitive(answer, "errors")) {
        snprintf(err, errlen, "the server refused the StarTrack");
        r = ARC_UNREACHABLE;
    }
    cJSON_Delete(answer);
    return r;
}

void arc_json_free(void *answer)
{
    cJSON_Delete(answer);
}

int arc_session_load(char *base, size_t baselen, arc_session_t *session)
{
    memset(session, 0, sizeof(*session));
    base[0] = 0;
    FILE *f = fopen(SESSION_FILE, "rb");
    if (!f)
        return 0;
    char text[4096];
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = 0;
    cJSON *o = cJSON_Parse(text);
    if (!o)
        return 0;
    copy(base, baselen, str(o, "server"));
    copy(session->refresh, sizeof session->refresh, str(o, "refreshToken"));
    copy(session->user_name, sizeof session->user_name, str(o, "userName"));
    copy(session->display_name, sizeof session->display_name, str(o, "displayName"));
    cJSON_Delete(o);
    return base[0] != 0;
}

int arc_session_save(const char *base, const arc_session_t *session)
{
#ifdef SIGNIN_TOUR
    // The tour's made-up sessions never replace the real one saved on the card.
    (void)base;
    (void)session;
    return 1;
#endif
    mkdir(SESSION_DIR, 0777);
    cJSON *o = pairs("server", base, "refreshToken", session->refresh, "userName", session->user_name, "displayName",
                     session->display_name, NULL);
    char *text = cJSON_Print(o);
    cJSON_Delete(o);
    if (!text)
        return 0;
    // Removed first: opening for writing doesn't always cut the old file short (Vita3K keeps its tail).
    remove(SESSION_FILE);
    FILE *f = fopen(SESSION_FILE, "wb");
    int ok = f && fputs(text, f) >= 0;
    if (f)
        fclose(f);
    free(text);
    return ok;
}

void arc_session_forget(void)
{
    // Keep the server's address for next time; drop who and the token.
    char base[256];
    arc_session_t s;
    if (arc_session_load(base, sizeof base, &s)) {
        memset(&s, 0, sizeof s);
        arc_session_save(base, &s);
    }
}
