/*
 * feed.h - staged-diagnostics InnerTube fetch client.
 *
 * Portable C99: no platform headers, no JSON library. The sceSsl / sceHttp /
 * sceHttpReadData calls live behind feed_transport_t, so native/src/main_ps4.c
 * supplies the real PS4 functions and test_feed.c supplies POSIX sockets +
 * OpenSSL on the host.
 *
 * Every fetch ends with exactly one one-line status string for the TV overlay,
 * naming the first stage that failed plus the host attempted:
 *
 *   SSL_INIT host=www.youtube.com
 *   HTTP_INIT host=www.youtube.com
 *   NET_CONN host=www.youtube.com
 *   HTTP_STATUS=403 host=www.youtube.com
 *   BYTES=0 host=www.youtube.com
 *   PARSED=0 host=www.youtube.com
 *   OK BYTES=707631 PARSED=19 host=www.youtube.com
 *
 * See research/innertube-findings.md section 6 for what each stage proves.
 */
#ifndef FEED_H
#define FEED_H

#include <stddef.h>
#include <stdint.h>

#include "innertube.h"

/* Endpoint (ANDROID_VR search, verified HTTP 200 on 2026-12-05). */
#define FEED_HOST         "www.youtube.com"
#define FEED_PATH         "/youtubei/v1/search"
#define FEED_PORT         443
#define FEED_CONTENT_TYPE "application/json"
#define FEED_USER_AGENT \
    "com.google.android.apps.youtube.vr.oculus/1.60.19 (Linux; U; Android 12; en_US)"

/*
 * 1 MiB body cap. The live search response is ~700 KiB (707,631 bytes on the
 * captured fixture), which is why the old 96 KiB cap truncated every request.
 * Exceeding this marks the fetch truncated and reports BYTES=<cap>.
 */
#define FEED_BODY_CAP   (1024u * 1024u)

#define FEED_HOST_CAP   96
#define FEED_STATUS_CAP 96

typedef enum {
    FEED_STAGE_OK = 0,
    FEED_STAGE_SSL_INIT,
    FEED_STAGE_HTTP_INIT,
    FEED_STAGE_NET_CONN,
    FEED_STAGE_HTTP_REQUEST,
    FEED_STAGE_HTTP_STATUS,
    FEED_STAGE_BYTES,
    FEED_STAGE_PARSED
} feed_stage_t;

typedef struct {
    feed_stage_t stage;   /* first failing stage, or FEED_STAGE_OK */
    int32_t code;         /* HTTP status code, or transport rc of the failure */
    size_t bytes;         /* body bytes received (== FEED_BODY_CAP if truncated) */
    int32_t parsed;       /* video entries the parser produced */
    int32_t truncated;    /* 1 if the body exceeded FEED_BODY_CAP */
    char host[FEED_HOST_CAP];
    char line[FEED_STATUS_CAP]; /* filled by feed_format_status() */
} feed_diag_t;

/*
 * Thin transport interface. Every function returns >= 0 on success and < 0 on
 * failure, except read_data which follows sceHttpReadData: > 0 bytes read,
 * 0 at end of body, < 0 on error.
 *
 * PS4 mapping:
 *   ssl_init     -> sceSslInit
 *   http_init    -> sceHttpInit (using the sceNetPoolCreate id as memId)
 *   net_conn     -> sceHttpCreateConnectionWithURL (+ open the request)
 *   send_request -> the request body write for the POST
 *   http_status  -> sceHttpGetStatusCode
 *   read_data    -> sceHttpReadData
 *   close        -> tear the connection down; may be NULL
 */
typedef struct {
    int32_t (*ssl_init)(void *ctx);
    int32_t (*http_init)(void *ctx);
    int32_t (*net_conn)(void *ctx, const char *host, int32_t port);
    int32_t (*send_request)(void *ctx, const char *host, const char *path,
                            const char *content_type, const char *user_agent,
                            const char *body, size_t body_len);
    int32_t (*http_status)(void *ctx);
    int32_t (*read_data)(void *ctx, char *buf, size_t cap);
    void (*close)(void *ctx);
    void *ctx;
} feed_transport_t;

/*
 * Builds the request body, runs the transport stages in order, reads the whole
 * body into a 1 MiB buffer until read_data returns <= 0, then parses it.
 * Returns 1 if the fetch produced at least one video, 0 otherwise; either way
 * `diag` describes every stage and `diag->line` holds the TV status string.
 * Requires a non-NULL transport with all callbacks except close() set.
 */
int32_t feed_fetch_search(const feed_transport_t *t, const char *query,
                          innertube_result_t *videos, feed_diag_t *diag);

/*
 * Renders `d` into out as the one-line TV status. Always NUL-terminates.
 * Returns the string length, or 0 if out is NULL or out_cap is 0.
 */
int32_t feed_format_status(const feed_diag_t *d, char *out, size_t out_cap);

#endif /* FEED_H */
