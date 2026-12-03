// Arcanist's sign-in (REST /rest/v1, see docs/sign-in.md): server info, a device's code (QR), user and password with a
// second factor by code only (authenticator app or recovery code; passkeys are the browser's), pairing an authenticator
// app when the server requires one, refresh and sign-out, and the session kept on the memory card.
// Every call blocks (HTTP): run them from a job (src/job.h).
#ifndef ARCANIST_H
#define ARCANIST_H
#include <stddef.h>

// What a call ended in. The codes the user can act on are apart; anything else is ARC_ERROR with the server's code
// (or curl's words) in the error text.
typedef enum {
    ARC_OK = 0,
    ARC_UNREACHABLE,         // no answer: address, network, TLS
    ARC_ERROR,               // an answer we can't use
    ARC_INVALID_CREDENTIALS, // user or password
    ARC_DISABLED,            // account_disabled
    ARC_THROTTLED,           // too_many_requests
    ARC_SECOND_FACTOR,       // second_factor_required: ask for a code
    ARC_SETUP_REQUIRED,      // second_factor_setup_required: pair an authenticator app first
    ARC_INVALID_CODE,        // invalid_second_factor: try again
    ARC_CHALLENGE_EXPIRED,   // second_factor_expired: back to the password
    ARC_PENDING,             // browser_login_pending: nobody answered yet
    ARC_SLOW_DOWN,           // browser_login_slow_down
    ARC_DENIED,              // browser_login_denied
    ARC_EXPIRED,             // browser_login_expired
    ARC_SESSION_ENDED,       // the refresh token no longer works
    ARC_INVITATION_INVALID,  // invitation_invalid: used, revoked or expired
} arc_result_t;

// The second factors the login accepts (`methods`).
#define ARC_METHOD_TOTP 1
#define ARC_METHOD_RECOVERY 2
#define ARC_METHOD_PASSKEY 4

typedef struct {
    char base[256]; // http(s)://host[:port], no trailing slash
    char name[64];
    char version[48];
    int device_login;   // BROWSER_LOGIN: the device's code (QR)
    int second_factor;  // SECOND_FACTOR
} arc_server_t;

typedef struct {
    char access[2048];
    char refresh[512];
    char user_name[96];
    char display_name[96];
} arc_session_t;

typedef struct {
    char device_code[160];
    char user_code[32];
    char url[300];          // where to type the code
    char url_complete[360]; // the same with the code: the QR
    int expires_in, interval;
} arc_device_t;

typedef struct {
    char challenge[512];
    int methods;
} arc_second_factor_t;

#define ARC_RECOVERY_CODES 16

typedef struct {
    char secret[128];
    char uri[512]; // otpauth://…: the QR for the authenticator app
} arc_totp_t;

// "192.168.1.20" → "http://192.168.1.20:8484" (Arcanist's port); a scheme or a port given are kept.
void arc_normalize(const char *typed, char *base, size_t size);

arc_result_t arc_server_info(const char *base, arc_server_t *out, char *err, size_t errlen);
arc_result_t arc_device_start(const arc_server_t *s, const char *client, const char *device, arc_device_t *out, char *err, size_t errlen);
arc_result_t arc_device_poll(const arc_server_t *s, const arc_device_t *d, arc_session_t *out, char *err, size_t errlen);
arc_result_t arc_login(const arc_server_t *s, const char *user, const char *password, const char *device, arc_session_t *out,
                       arc_second_factor_t *factor, char *err, size_t errlen);
arc_result_t arc_second_factor(const arc_server_t *s, const char *challenge, const char *code, arc_session_t *out, char *err, size_t errlen);
arc_result_t arc_totp_setup(const arc_server_t *s, const char *challenge, arc_totp_t *out, char *err, size_t errlen);
// Pairs the app with its first code and signs in; `codes` gets the recovery codes (shown once).
arc_result_t arc_totp_confirm(const arc_server_t *s, const char *challenge, const char *code, arc_session_t *out,
                              char codes[ARC_RECOVERY_CODES][32], int *count, char *err, size_t errlen);
arc_result_t arc_refresh(const arc_server_t *s, arc_session_t *session, char *err, size_t errlen);
void arc_logout(const arc_server_t *s, const arc_session_t *session);

// What an invitation leads to (public/invitations/check, no account; it doesn't use the invitation up).
typedef struct {
    char server_url[256];
    char invited_by[96];
    int signup_allowed;
} arc_invitation_t;
arc_result_t arc_invitation_check(const char *base, const char *code, arc_invitation_t *out, char *err, size_t errlen);

// ── Signed in: the library and the player's calls, from any thread.
// The session they use (set once signed in). Its access token is refreshed when the server says it expired (401), and
// the new tokens saved; when the refresh token no longer works either, arc_auth_ended() says so: sign in again.
void arc_auth_set(const arc_server_t *s, const arc_session_t *session);
void arc_auth_clear(void);
void arc_auth_get(arc_server_t *s, arc_session_t *session);
int arc_auth_ended(void);
// Offline, trying the server again: its info, then a fresh access token. ARC_OK, ARC_UNREACHABLE or ARC_SESSION_ENDED.
arc_result_t arc_auth_reconnect(void);
// A call to `path` under /rest/v1 ("/albums?first=50"): `body` a JSON object or NULL; *answer the parsed answer (free it
// with arc_json_free), or NULL.
arc_result_t arc_api(const char *method, const char *path, const char *body, void **answer, char *err, size_t errlen);
// Stars or unstars a track (the account's StarTracks).
arc_result_t arc_star(const char *track_id, int starred, char *err, size_t errlen);
void arc_json_free(void *answer);
// The server's address + a path it gave (a track's streamUrl, "/rest/v1/stream/…?st=…").
void arc_url(const char *path, char *out, size_t size);
// `text` as a URL's query value.
void arc_escape(const char *text, char *out, size_t size);
// The access token as it is now (a download that sends it).
const char *arc_access_token(char *out, size_t size);

// ux0:data/arcanist/session.json: the server's address, the refresh token and who.
int arc_session_load(char *base, size_t baselen, arc_session_t *session);
int arc_session_save(const char *base, const arc_session_t *session);
void arc_session_forget(void);

#endif
