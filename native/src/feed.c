/*
 * feed.c - staged-diagnostics InnerTube fetch client (platform-free C99).
 *
 * The point of this file is that a blank TV screen is never the only symptom:
 * whichever stage fails first is named, together with the host attempted, so
 * the on-screen line distinguishes TLS init from HTTP init from DNS/TCP from
 * an HTTP error code from a truncated body from a parse that found nothing.
 *
 * Body handling: a single 1 MiB buffer, filled by a read-until-rc<=0 loop. If
 * the response fills the buffer the loop keeps draining to EOF (so the
 * connection is left consistent) and the fetch reports BYTES=<cap> TRUNCATED
 * instead of silently parsing a half body.
 */
#include "feed.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FEED_QUERY_CAP 512

static void diag_reset(feed_diag_t *d)
{
    memset(d, 0, sizeof(*d));
    d->stage = FEED_STAGE_OK;
    strncpy(d->host, FEED_HOST, sizeof(d->host) - 1);
    d->host[sizeof(d->host) - 1] = '\0';
}

static int32_t fail(feed_diag_t *d, feed_stage_t stage, int32_t code)
{
    d->stage = stage;
    d->code = code;
    return 0;
}

int32_t feed_format_status(const feed_diag_t *d, char *out, size_t out_cap)
{
    int32_t n = 0;

    if (!out || out_cap == 0) {
        return 0;
    }
    if (!d) {
        out[0] = '\0';
        return 0;
    }

    switch (d->stage) {
    case FEED_STAGE_SSL_INIT:
        n = snprintf(out, out_cap, "SSL_INIT host=%s", d->host);
        break;
    case FEED_STAGE_HTTP_INIT:
        n = snprintf(out, out_cap, "HTTP_INIT host=%s", d->host);
        break;
    case FEED_STAGE_NET_CONN:
        n = snprintf(out, out_cap, "NET_CONN=%ld host=%s",
                     (long)d->code, d->host);
        break;
    case FEED_STAGE_HTTP_REQUEST:
        n = snprintf(out, out_cap, "HTTP_REQUEST=%ld host=%s",
                     (long)d->code, d->host);
        break;
    case FEED_STAGE_HTTP_STATUS:
        n = snprintf(out, out_cap, "HTTP_STATUS=%ld host=%s",
                     (long)d->code, d->host);
        break;
    case FEED_STAGE_BYTES:
        if (d->truncated) {
            n = snprintf(out, out_cap, "BYTES=%lu TRUNCATED host=%s",
                         (unsigned long)d->bytes, d->host);
        } else {
            n = snprintf(out, out_cap, "BYTES=%lu host=%s",
                         (unsigned long)d->bytes, d->host);
        }
        break;
    case FEED_STAGE_PARSED:
        n = snprintf(out, out_cap, "PARSED=%ld host=%s",
                     (long)d->parsed, d->host);
        break;
    case FEED_STAGE_OK:
    default:
        n = snprintf(out, out_cap, "OK BYTES=%lu PARSED=%ld host=%s",
                     (unsigned long)d->bytes, (long)d->parsed, d->host);
        break;
    }

    if (n < 0) {
        out[0] = '\0';
        return 0;
    }
    if ((size_t)n >= out_cap) { /* snprintf truncated: report what is there */
        return (int32_t)(out_cap - 1);
    }
    return n;
}

int32_t feed_fetch_search(const feed_transport_t *t, const char *query,
                          innertube_result_t *videos, feed_diag_t *diag)
{
    char req_body[FEED_QUERY_CAP];
    char *body = NULL;
    int32_t req_len;
    int32_t rc;
    int32_t read_rc = 0;
    int32_t status;
    int32_t parsed;
    size_t total = 0;
    int truncated = 0;

    if (!diag) {
        return 0;
    }
    diag_reset(diag);
    if (!videos) {
        return fail(diag, FEED_STAGE_PARSED, 0);
    }
    memset(videos, 0, sizeof(*videos));
    if (!t || !t->ssl_init || !t->http_init || !t->net_conn ||
        !t->send_request || !t->http_status || !t->read_data || !query) {
        return fail(diag, FEED_STAGE_NET_CONN, 0);
    }

    req_len = innertube_build_search_body(query, req_body, sizeof(req_body));
    if (req_len <= 0) {
        return fail(diag, FEED_STAGE_PARSED, req_len);
    }

    /* body buffer is heap-allocated: 1 MiB does not belong on a PS4 stack */
    body = (char *)malloc(FEED_BODY_CAP + 1);
    if (!body) {
        return fail(diag, FEED_STAGE_BYTES, 0);
    }

    rc = t->ssl_init(t->ctx);
    if (rc < 0) {
        free(body);
        return fail(diag, FEED_STAGE_SSL_INIT, rc);
    }

    rc = t->http_init(t->ctx);
    if (rc < 0) {
        free(body);
        return fail(diag, FEED_STAGE_HTTP_INIT, rc);
    }

    rc = t->net_conn(t->ctx, FEED_HOST, FEED_PORT);
    if (rc < 0) {
        free(body);
        return fail(diag, FEED_STAGE_NET_CONN, rc);
    }

    rc = t->send_request(t->ctx, FEED_HOST, FEED_PATH, FEED_CONTENT_TYPE,
                         FEED_USER_AGENT, req_body, (size_t)req_len);
    if (rc < 0) {
        if (t->close) {
            t->close(t->ctx);
        }
        free(body);
        return fail(diag, FEED_STAGE_HTTP_REQUEST, rc);
    }

    status = t->http_status(t->ctx);
    if (status < 0) {
        if (t->close) {
            t->close(t->ctx);
        }
        free(body);
        return fail(diag, FEED_STAGE_HTTP_STATUS, status);
    }
    if (status != 200) {
        if (t->close) {
            t->close(t->ctx);
        }
        free(body);
        return fail(diag, FEED_STAGE_HTTP_STATUS, status);
    }

    /*
     * Read until rc <= 0 (EOF). Bytes past the cap are drained, not parsed.
     */
    for (;;) {
        if (total < FEED_BODY_CAP) {
            rc = t->read_data(t->ctx, body + total, FEED_BODY_CAP - total);
            if (rc > 0) {
                total += (size_t)rc;
                continue;
            }
            if (rc < 0) {
                read_rc = rc;
            }
            break;
        } else {
            char scratch[4096];
            rc = t->read_data(t->ctx, scratch, sizeof(scratch));
            if (rc > 0) {
                truncated = 1;
                continue;
            }
            if (rc < 0) {
                read_rc = rc;
            }
            break;
        }
    }

    if (t->close) {
        t->close(t->ctx);
    }

    diag->bytes = total;
    diag->truncated = truncated;
    if (read_rc < 0 || truncated) {
        free(body);
        return fail(diag, FEED_STAGE_BYTES, read_rc);
    }
    if (total == 0) {
        free(body);
        return fail(diag, FEED_STAGE_BYTES, 0);
    }

    body[total] = '\0';
    parsed = innertube_parse_search(body, total, videos);
    free(body);

    diag->parsed = videos->count;
    diag->code = status;
    if (parsed <= 0 || videos->count <= 0) {
        return fail(diag, FEED_STAGE_PARSED, parsed);
    }

    diag->stage = FEED_STAGE_OK;
    diag->code = status;
    return 1;
}
