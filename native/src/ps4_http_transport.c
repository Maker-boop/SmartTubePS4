/* PS4 SceNet/SceSsl/SceHttp adapter for the portable feed client. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <orbis/Net.h>

#include "feed.h"
#include "ps4_http_transport.h"

/* The toolchain image's Net.h declares these symbols as void, but the PS4 ABI
   returns initialization status and an allocated pool id. */
extern int32_t sceNetInit_rc(void) __asm__("sceNetInit");
extern int32_t sceNetPoolCreate_rc(const char *name, int32_t size,
                                   int32_t flags) __asm__("sceNetPoolCreate");
extern int32_t sceSslInit(size_t poolSize);
extern int32_t sceSslTerm(void);
extern int32_t sceHttpInit(int32_t memId, int32_t sslId, size_t poolSize);
extern int32_t sceHttpTerm(int32_t httpCtxId);
extern int32_t sceHttpCreateTemplate(int32_t httpCtxId, const char *userAgent,
                                     int32_t httpVer, int32_t proxy);
extern int32_t sceHttpDeleteTemplate(int32_t templateId);
extern int32_t sceHttpCreateConnectionWithURL(int32_t templateId,
                                              const char *url, int32_t keepalive);
extern int32_t sceHttpDeleteConnection(int32_t connectionId);
extern int32_t sceHttpCreateRequest(int32_t connId, int32_t method,
                                    const char *path, uint64_t contentLength);
extern int32_t sceHttpDeleteRequest(int32_t requestId);
extern int32_t sceHttpAddRequestHeader(int32_t requestId, const char *name,
                                       const char *value, uint32_t mode);
extern int32_t sceHttpSendRequest(int32_t requestId, const void *postData, size_t size);
extern int32_t sceHttpGetStatusCode(int32_t requestId, int32_t *statusCode);
extern int32_t sceHttpReadData(int32_t requestId, void *data, uint32_t size);

#define ORBIS_METHOD_POST 1
#define ORBIS_HTTP_VERSION_1_1 2
#define NET_POOL_SIZE (16 * 1024)
#define HTTP_POOL_SIZE (1024 * 1024)
#define SSL_POOL_SIZE (1024 * 1024)

static int g_net_ready;
static int32_t g_net_pool_id = -1, g_ssl_id = -1, g_http_id = -1;
static struct {
    int32_t template_id, conn_id, request_id;
    char url[192];
} g_req = {-1, -1, -1, {0}};

static int32_t ssl_stage_init(void)
{
    int32_t rc;
    if (g_ssl_id >= 0) return 0;
    rc = sceNetInit_rc();
    if (rc < 0) return rc;
    g_net_ready = 1;
    g_net_pool_id = sceNetPoolCreate_rc("SmartTubePS4", NET_POOL_SIZE, 0);
    if (g_net_pool_id < 0) {
        (void)sceNetTerm();
        g_net_ready = 0;
        return g_net_pool_id;
    }
    rc = sceSslInit(SSL_POOL_SIZE);
    if (rc < 0) {
        (void)sceNetPoolDestroy(g_net_pool_id);
        g_net_pool_id = -1;
        (void)sceNetTerm();
        g_net_ready = 0;
        return rc;
    }
    g_ssl_id = rc;
    return 0;
}

static int32_t http_stage_init(void)
{
    int32_t rc;
    if (g_http_id >= 0) return 0;
    if (g_ssl_id < 0 || g_net_pool_id < 0) return -1;
    rc = sceHttpInit(g_net_pool_id, g_ssl_id, HTTP_POOL_SIZE);
    if (rc < 0) return rc;
    g_http_id = rc;
    return 0;
}

static int32_t tp_ssl_init(void *ctx)
{
    (void)ctx;
    return ssl_stage_init();
}

static int32_t tp_http_init(void *ctx)
{
    (void)ctx;
    return http_stage_init();
}

static int32_t tp_net_conn(void *ctx, const char *host, int32_t port)
{
    (void)ctx;
    (void)port;
    if (g_http_id < 0) return -1;
    (void)snprintf(g_req.url, sizeof(g_req.url), "https://%s%s", host, FEED_PATH);
    g_req.template_id = sceHttpCreateTemplate(g_http_id, FEED_USER_AGENT,
                                               ORBIS_HTTP_VERSION_1_1, 1);
    if (g_req.template_id < 0) return g_req.template_id;
    g_req.conn_id = sceHttpCreateConnectionWithURL(g_req.template_id, g_req.url, 1);
    if (g_req.conn_id < 0) {
        (void)sceHttpDeleteTemplate(g_req.template_id);
        g_req.template_id = -1;
        return g_req.conn_id;
    }
    return 0;
}

static int32_t tp_send_request(void *ctx, const char *host, const char *path,
                               const char *content_type, const char *user_agent,
                               const char *body, size_t body_len)
{
    int32_t rc;
    (void)ctx;
    (void)host;
    (void)user_agent;
    if (g_req.conn_id < 0) return -1;
    g_req.request_id = sceHttpCreateRequest(g_req.conn_id, ORBIS_METHOD_POST,
                                             path, (uint64_t)body_len);
    if (g_req.request_id < 0) return g_req.request_id;
    rc = sceHttpAddRequestHeader(g_req.request_id, "Accept", "application/json", 0);
    if (rc < 0) return rc;
    rc = sceHttpAddRequestHeader(g_req.request_id, "Content-Type",
                                 content_type ? content_type : FEED_CONTENT_TYPE, 0);
    if (rc < 0) return rc;
    return sceHttpSendRequest(g_req.request_id, body, body_len);
}

static int32_t tp_http_status(void *ctx)
{
    int32_t code = 0;
    (void)ctx;
    if (g_req.request_id < 0) return -1;
    if (sceHttpGetStatusCode(g_req.request_id, &code) < 0) return -1;
    return code;
}

static int32_t tp_read_data(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    if (g_req.request_id < 0 || cap == 0) return -1;
    return sceHttpReadData(g_req.request_id, buf, (uint32_t)cap);
}

static void tp_close(void *ctx)
{
    (void)ctx;
    if (g_req.request_id >= 0) {
        (void)sceHttpDeleteRequest(g_req.request_id);
        g_req.request_id = -1;
    }
    if (g_req.conn_id >= 0) {
        (void)sceHttpDeleteConnection(g_req.conn_id);
        g_req.conn_id = -1;
    }
    if (g_req.template_id >= 0) {
        (void)sceHttpDeleteTemplate(g_req.template_id);
        g_req.template_id = -1;
    }
}

static const feed_transport_t g_transport = {
    tp_ssl_init, tp_http_init, tp_net_conn, tp_send_request,
    tp_http_status, tp_read_data, tp_close, NULL
};

int smarttube_http_transport_init(void)
{
    int32_t rc = ssl_stage_init();
    if (rc < 0) return (int)rc;
    rc = http_stage_init();
    if (rc < 0) {
        (void)sceSslTerm();
        g_ssl_id = -1;
        if (g_net_pool_id >= 0) {
            (void)sceNetPoolDestroy(g_net_pool_id);
            g_net_pool_id = -1;
        }
        (void)sceNetTerm();
        g_net_ready = 0;
        return (int)rc;
    }
    return 0;
}

int smarttube_http_transport_ready(void)
{
    return g_http_id >= 0;
}

const feed_transport_t *smarttube_http_transport(void)
{
    return &g_transport;
}

void smarttube_http_transport_shutdown(void)
{
    tp_close(NULL);
    if (g_http_id >= 0) {
        (void)sceHttpTerm(g_http_id);
        g_http_id = -1;
    }
    if (g_ssl_id >= 0) {
        (void)sceSslTerm();
        g_ssl_id = -1;
    }
    if (g_net_pool_id >= 0) {
        (void)sceNetPoolDestroy(g_net_pool_id);
        g_net_pool_id = -1;
    }
    if (g_net_ready) {
        (void)sceNetTerm();
        g_net_ready = 0;
    }
}
