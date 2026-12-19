/* PS4 SceNet/SceSsl/SceHttp adapter for the portable feed client. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <orbis/Net.h>
#include <orbis/libkernel.h>

#include "feed.h"
#include "innertube.h"
#include "release_metadata.h"
#include "ps4_http_transport.h"
#include "boot_log.h"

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
extern int32_t sceHttpAbortRequest(int32_t requestId);
extern int32_t sceHttpDeleteRequest(int32_t requestId);
extern int32_t sceHttpAddRequestHeader(int32_t requestId, const char *name,
                                       const char *value, uint32_t mode);
extern int32_t sceHttpSendRequest(int32_t requestId, const void *postData, size_t size);
extern int32_t sceHttpGetStatusCode(int32_t requestId, int32_t *statusCode);
extern int32_t sceHttpGetResponseContentLength(int32_t requestId, int32_t *result, size_t *contentLength);
extern int32_t sceHttpGetAllResponseHeaders(int32_t requestId, char **header, size_t *headerSize);
extern int32_t sceHttpCreateRequestWithURL(int32_t connId, int32_t method, const char *url, uint64_t contentLength);
extern int32_t sceHttpReadData(int32_t requestId, void *data, uint32_t size);
extern int32_t sceHttpSetConnectTimeOut(int32_t id, uint32_t usec);
extern int32_t sceHttpSetRecvTimeOut(int32_t id, uint32_t usec);
extern int32_t sceHttpSetAutoRedirect(int32_t id, int32_t enabled);
extern int32_t sceHttpsEnableOption(int32_t id, uint32_t flags);

#define ORBIS_METHOD_GET 0
#define ORBIS_METHOD_POST 1
#define ORBIS_METHOD_HEAD 2
#define AVPLAYER_HTTP_TIMEOUT_US 15000000u
#define THUMBNAIL_HTTP_TIMEOUT_US 10000000u
#define THUMBNAIL_HTTP_BODY_CAP (512u * 1024u)
#define THUMBNAIL_HTTP_READ_CHUNK 4096u
#define ORBIS_HTTP_VERSION_1_1 2

/* OpenOrbis 0.5.1's bundled headers do not expose the content-length enum
   from the newer upstream header tree. Keep the documented ABI values local. */
enum {
    ST_HTTP_CONTENTLEN_EXIST = 0,
    ST_HTTP_CONTENTLEN_NOT_FOUND = 1,
    ST_HTTP_CONTENTLEN_CHUNK_ENC = 2
};
#define NET_POOL_SIZE (16 * 1024)
#define HTTP_POOL_SIZE (1024 * 1024)
#define SSL_POOL_SIZE (1024 * 1024)

static int g_net_ready;
static int32_t g_net_pool_id = -1, g_ssl_id = -1, g_http_id = -1;
static char g_youtube_visitor_data[512];
/* AvPlayer invokes file reads from its own small-stack decoder thread. SceHttp
   rejects sceHttpCreateTemplate there with 0x80431076 (INSUFFICIENT_STACKSIZE).
   Marshal random-access reads to this dedicated 1 MiB-stack worker instead. */
#define AVPLAYER_HTTP_WORKER_STACK_SIZE (1024u * 1024u)
typedef struct avplayer_http_job {
    char url[16384];
    char range[96];
    uint8_t *buffer;
    uint32_t length;
    uint64_t total_size;
    int32_t rc;
} avplayer_http_job_t;
static OrbisPthread g_avplayer_http_worker_thread;
static volatile int g_avplayer_http_worker_state;
static volatile int g_avplayer_http_worker_start_lock;
static volatile int g_avplayer_http_worker_stop;
static volatile int g_avplayer_http_job_lock;
static volatile int g_avplayer_http_job_state;
static avplayer_http_job_t g_avplayer_http_job;

static int32_t avplayer_http_request(const char *url,int method,
                                     const char *range,uint8_t *out,
                                     uint32_t out_len,uint64_t *content_len);

static void *avplayer_http_worker_main(void *unused)
{
    (void)unused;
    __atomic_store_n(&g_avplayer_http_worker_state,1,__ATOMIC_RELEASE);
    smarttube_boot_log("[AVPLAYER HTTP] range worker ready stack=%u",AVPLAYER_HTTP_WORKER_STACK_SIZE); fflush(stderr);
    while(!__atomic_load_n(&g_avplayer_http_worker_stop,__ATOMIC_ACQUIRE)) {
        if(__atomic_load_n(&g_avplayer_http_job_state,__ATOMIC_ACQUIRE)==1) {
            uint64_t total_size=0;
            int32_t rc=avplayer_http_request(g_avplayer_http_job.url,ORBIS_METHOD_GET,
                g_avplayer_http_job.range,g_avplayer_http_job.buffer,
                g_avplayer_http_job.length,&total_size);
            g_avplayer_http_job.total_size=total_size;
            g_avplayer_http_job.rc=rc;
            __atomic_store_n(&g_avplayer_http_job_state,2,__ATOMIC_RELEASE);
        } else {
            sceKernelUsleep(1000);
        }
    }
    __atomic_store_n(&g_avplayer_http_worker_state,0,__ATOMIC_RELEASE);
    return NULL;
}

static int avplayer_http_worker_start(void)
{
    int rc=0;
    if(__atomic_load_n(&g_avplayer_http_worker_state,__ATOMIC_ACQUIRE)==1) return 0;
    while(__atomic_exchange_n(&g_avplayer_http_worker_start_lock,1,__ATOMIC_ACQUIRE))
        sceKernelUsleep(1000);
    if(__atomic_load_n(&g_avplayer_http_worker_state,__ATOMIC_ACQUIRE)==1) goto done;
    {
        OrbisPthreadAttr attr;
        rc=scePthreadAttrInit(&attr);
        if(rc==0) {
            rc=scePthreadAttrSetstacksize(&attr,AVPLAYER_HTTP_WORKER_STACK_SIZE);
            if(rc==0) rc=scePthreadCreate(&g_avplayer_http_worker_thread,&attr,
                avplayer_http_worker_main,NULL,"stb_avhttp");
            (void)scePthreadAttrDestroy(&attr);
        }
    }
    if(rc==0) {
        unsigned wait_ms=0;
        while(__atomic_load_n(&g_avplayer_http_worker_state,__ATOMIC_ACQUIRE)!=1 && wait_ms<5000u) {
            sceKernelUsleep(1000);
            wait_ms++;
        }
        if(__atomic_load_n(&g_avplayer_http_worker_state,__ATOMIC_ACQUIRE)!=1) rc=-1;
    }
    if(rc<0) smarttube_boot_log("[AVPLAYER HTTP] range worker start failed rc=%d",rc);
done:
    __atomic_store_n(&g_avplayer_http_worker_start_lock,0,__ATOMIC_RELEASE);
    return rc;
}

static int32_t avplayer_http_read_on_worker(const char *url,const char *range,
                                            uint8_t *buffer,uint32_t length,
                                            uint64_t *total_size)
{
    int32_t rc;
    if(total_size) *total_size=0;
    if(!url||!range||!buffer||length==0||strlen(url)>=sizeof(g_avplayer_http_job.url)||
       strlen(range)>=sizeof(g_avplayer_http_job.range)) return -1;
    rc=avplayer_http_worker_start();
    if(rc<0) return rc;
    while(__atomic_exchange_n(&g_avplayer_http_job_lock,1,__ATOMIC_ACQUIRE))
        sceKernelUsleep(1000);
    (void)snprintf(g_avplayer_http_job.url,sizeof(g_avplayer_http_job.url),"%s",url);
    (void)snprintf(g_avplayer_http_job.range,sizeof(g_avplayer_http_job.range),"%s",range);
    g_avplayer_http_job.buffer=buffer;
    g_avplayer_http_job.length=length;
    g_avplayer_http_job.total_size=0;
    g_avplayer_http_job.rc=-1;
    __atomic_store_n(&g_avplayer_http_job_state,1,__ATOMIC_RELEASE);
    while(__atomic_load_n(&g_avplayer_http_job_state,__ATOMIC_ACQUIRE)!=2)
        sceKernelUsleep(1000);
    rc=g_avplayer_http_job.rc;
    if(total_size) *total_size=g_avplayer_http_job.total_size;
    __atomic_store_n(&g_avplayer_http_job_state,0,__ATOMIC_RELEASE);
    __atomic_store_n(&g_avplayer_http_job_lock,0,__ATOMIC_RELEASE);
    smarttube_boot_log("[AVPLAYER HTTP] range worker completed rc=%d bytes=%u total_size=%llu",
        rc,length,(unsigned long long)(total_size?*total_size:0)); fflush(stderr);
    return rc;
}

static void *avplayer_http_worker_main(void *unused);
static int avplayer_http_worker_start(void);
static int32_t avplayer_http_read_on_worker(const char *url,const char *range,
                                            uint8_t *buffer,uint32_t length,
                                            uint64_t *total_size);

static int g_youtube_visitor_data_loaded;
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

const feed_transport_t *smarttube_http_transport(void)
{
    return &g_transport;
}

/*
 * Download one allowlisted thumbnail into caller-owned memory.
 *
 * This routine is intentionally separate from the feed request state above:
 * every call owns its template, connection and request handles. Call it only
 * from the dedicated background thumbnail worker, never from render().
 * The worker must be joined before smarttube_http_transport_shutdown().
 */
int32_t smarttube_thumbnail_http_get(const char *url, uint8_t *out,
                                     size_t out_cap, size_t *out_size)
{
    int32_t template_id = -1, conn_id = -1, request_id = -1;
    int32_t rc, status = 0;
    const char *path;
    size_t url_len, total = 0;
    uint8_t probe;

    if (out_size) *out_size = 0;
    if (!url || !out || !out_size || out_cap == 0 ||
        out_cap > THUMBNAIL_HTTP_BODY_CAP ||
        !innertube_thumbnail_url_is_allowed(url) || g_http_id < 0)
        return -1;

    url_len = strlen(url);
    if (url_len >= INNERTUBE_THUMBNAIL_CAP) return -1;
    path = strchr(url + 8, '/');
    if (!path || path[1] == '\0') return -1;

    template_id = sceHttpCreateTemplate(g_http_id, FEED_USER_AGENT,
                                        ORBIS_HTTP_VERSION_1_1, 1);
    if (template_id < 0) { rc = template_id; goto cleanup; }
    rc = sceHttpSetConnectTimeOut(template_id, THUMBNAIL_HTTP_TIMEOUT_US);
    if (rc < 0) goto cleanup;
    rc = sceHttpSetRecvTimeOut(template_id, THUMBNAIL_HTTP_TIMEOUT_US);
    if (rc < 0) goto cleanup;
    /* Never follow a redirect away from the validated YouTube image host. */
    rc = sceHttpSetAutoRedirect(template_id, 0);
    if (rc < 0) goto cleanup;

    conn_id = sceHttpCreateConnectionWithURL(template_id, url, 0);
    if (conn_id < 0) { rc = conn_id; goto cleanup; }
    request_id = sceHttpCreateRequest(conn_id, ORBIS_METHOD_GET, path, 0);
    if (request_id < 0) { rc = request_id; goto cleanup; }

    rc = sceHttpAddRequestHeader(request_id, "Accept",
                                 "image/jpeg,*/*;q=0.1", 0);
    if (rc < 0) goto cleanup;
    rc = sceHttpAddRequestHeader(request_id, "Accept-Encoding", "identity", 0);
    if (rc < 0) goto cleanup;
    rc = sceHttpSendRequest(request_id, NULL, 0);
    if (rc < 0) goto cleanup;

    rc = sceHttpGetStatusCode(request_id, &status);
    if (rc < 0) goto cleanup;
    if (status != 200) { rc = -status; goto cleanup; }

    for (;;) {
        size_t remaining = out_cap - total;
        uint32_t want;
        int32_t got;
        if (remaining == 0) {
            got = sceHttpReadData(request_id, &probe, 1);
            if (got < 0) { rc = got; goto cleanup; }
            if (got > 0) { rc = -2; goto cleanup; }
            break;
        }
        want = remaining > THUMBNAIL_HTTP_READ_CHUNK
                   ? THUMBNAIL_HTTP_READ_CHUNK : (uint32_t)remaining;
        got = sceHttpReadData(request_id, out + total, want);
        if (got < 0) { rc = got; goto cleanup; }
        if (got == 0) break;
        if ((size_t)got > remaining) { rc = -2; goto cleanup; }
        total += (size_t)got;
    }

    if (total == 0) { rc = -3; goto cleanup; }
    *out_size = total;
    rc = 0;

cleanup:
    if (request_id >= 0) (void)sceHttpDeleteRequest(request_id);
    if (conn_id >= 0) (void)sceHttpDeleteConnection(conn_id);
    if (template_id >= 0) (void)sceHttpDeleteTemplate(template_id);
    return rc;
}



/* Fetch the single official GitHub latest-release endpoint. This deliberately
   does not accept a caller-supplied URL, follows no redirects, and caps the
   response so release JSON cannot consume unbounded memory. */
int32_t smarttube_release_metadata_http_get(char *out, size_t out_cap,
                                             size_t *out_size, int32_t *http_status)
{
    static const char endpoint[] =
        "https://api.github.com/repos/Maker-boop/SmartTubePS4/releases/latest";
    int32_t template_id=-1,conn_id=-1,request_id=-1;
    int32_t rc=-1,status=0;
    size_t total=0;
    uint8_t probe;
    if(out_size) *out_size=0;
    if(http_status) *http_status=0;
    if(!out || !out_size || !http_status || out_cap<2 || out_cap>65536u)
        return -1;
    rc=ssl_stage_init(); if(rc<0) return rc;
    rc=http_stage_init(); if(rc<0) return rc;
    template_id=sceHttpCreateTemplate(g_http_id,FEED_USER_AGENT,
                                      ORBIS_HTTP_VERSION_1_1,1);
    if(template_id<0) { rc=template_id; goto release_done; }
    rc=sceHttpSetConnectTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0) goto release_done;
    rc=sceHttpSetRecvTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0) goto release_done;
    rc=sceHttpSetAutoRedirect(template_id,0);
    if(rc<0) goto release_done;
    conn_id=sceHttpCreateConnectionWithURL(template_id,endpoint,0);
    if(conn_id<0) { rc=conn_id; goto release_done; }
    request_id=sceHttpCreateRequestWithURL(conn_id,ORBIS_METHOD_GET,endpoint,0);
    if(request_id<0) { rc=request_id; goto release_done; }
    rc=sceHttpAddRequestHeader(request_id,"Accept","application/vnd.github+json",0);
    if(rc<0) goto release_done;
    rc=sceHttpAddRequestHeader(request_id,"X-GitHub-Api-Version","2022-11-28",0);
    if(rc<0) goto release_done;
    rc=sceHttpAddRequestHeader(request_id,"Accept-Encoding","identity",0);
    if(rc<0) goto release_done;
    rc=sceHttpSendRequest(request_id,NULL,0);
    if(rc<0) goto release_done;
    rc=sceHttpGetStatusCode(request_id,&status);
    if(rc<0) goto release_done;
    *http_status=status;
    if(status!=200) { rc=-status; goto release_done; }
    for(;;) {
        size_t remaining=out_cap-1u-total;
        uint32_t want;
        int32_t got;
        if(remaining==0) {
            got=sceHttpReadData(request_id,&probe,1);
            if(got<0) { rc=got; goto release_done; }
            if(got>0) { rc=-2; goto release_done; }
            break;
        }
        want=remaining>4096u?4096u:(uint32_t)remaining;
        got=sceHttpReadData(request_id,out+total,want);
        if(got<0) { rc=got; goto release_done; }
        if(got==0) break;
        if((size_t)got>remaining) { rc=-2; goto release_done; }
        total+=(size_t)got;
    }
    if(total==0) { rc=-3; goto release_done; }
    out[total]='\0';
    *out_size=total;
    rc=0;
release_done:
    if(request_id>=0) (void)sceHttpDeleteRequest(request_id);
    if(conn_id>=0) (void)sceHttpDeleteConnection(conn_id);
    if(template_id>=0) (void)sceHttpDeleteTemplate(template_id);
    return rc;
}

/* AvPlayer uses random-access file callbacks. Each request owns its HTTP
   handles, follows redirects, and sends an explicit byte range for reads.
   Use SceHttp from the OpenOrbis SDK: libcurl is not part of this PS4 build. */

static int parse_u64_field(const char **cursor,const char *end,uint64_t *value) {
    uint64_t n=0;
    const char *p=*cursor;
    int digits=0;
    while(p<end && *p>='0' && *p<='9') {
        uint32_t d=(uint32_t)(*p-'0');
        if(n>(UINT64_MAX-d)/10u)return -1;
        n=n*10u+d;p++;digits=1;
    }
    if(!digits)return -1;
    *cursor=p;*value=n;return 0;
}
static int header_content_range(const char *headers,uint64_t *first,
                                uint64_t *last,uint64_t *total) {
    const char *p=headers;
    if(!headers||!first||!last||!total)return -1;
    while(*p) {
        const char *line=p,*colon;
        while(*p && *p!='\r' && *p!='\n')p++;
        colon=memchr(line,':',(size_t)(p-line));
        if(colon && (size_t)(colon-line)==13 &&
           strncasecmp(line,"Content-Range",13)==0) {
            const char *v=colon+1;
            uint64_t a,b,c;
            while(v<p && (*v==' '||*v=='\t'))v++;
            if((size_t)(p-v)<5 || strncasecmp(v,"bytes",5)!=0)return -1;
            v+=5;while(v<p && (*v==' '||*v=='\t'))v++;
            if(parse_u64_field(&v,p,&a)<0 || v>=p || *v++!='-' ||
               parse_u64_field(&v,p,&b)<0 || v>=p || *v++!='/' ||
               parse_u64_field(&v,p,&c)<0 || c==0 || a>b || b>=c)return -1;
            *first=a;*last=b;*total=c;return 0;
        }
        while(*p=='\r'||*p=='\n')p++;
    }
    return -1;
}

static int32_t avplayer_http_request(const char *url,int method,
                                     const char *range,uint8_t *out,
                                     uint32_t out_len,uint64_t *content_len)
{
    int32_t template_id=-1,conn_id=-1,request_id=-1;
    int32_t rc=-1,status=0;
    size_t response_len=0,header_size=0;
    int32_t content_len_type=0;
    uint32_t total=0;
    char *headers=NULL;

    if(content_len) *content_len=0;
    if(!url || (method==ORBIS_METHOD_GET && (!out || out_len==0))) return -1;
    if(strncmp(url,"https://",8)!=0 && strncmp(url,"http://",7)!=0) return -1;
    rc=ssl_stage_init(); if(rc<0) return rc;
    rc=http_stage_init(); if(rc<0) return rc;

    template_id=sceHttpCreateTemplate(g_http_id,"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",
                                      ORBIS_HTTP_VERSION_1_1,1);
    if(template_id<0) { rc=template_id; goto done; }
    rc=sceHttpSetConnectTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0) goto done;
    rc=sceHttpSetRecvTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0) goto done;
    rc=sceHttpSetAutoRedirect(template_id,1);
    if(rc<0) goto done;
    conn_id=sceHttpCreateConnectionWithURL(template_id,url,0);
    if(conn_id<0) { rc=conn_id; goto done; }
    request_id=sceHttpCreateRequestWithURL(conn_id,method,url,0);
    if(request_id<0) { rc=request_id; goto done; }
    rc=sceHttpAddRequestHeader(request_id,"User-Agent","Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",0);
    if(rc<0) goto done;
    rc=sceHttpAddRequestHeader(request_id,"Accept","*/*",0);
    if(rc<0) goto done;
    rc=sceHttpAddRequestHeader(request_id,"Accept-Encoding","identity",0);
    if(rc<0) goto done;
    if(range) {
        rc=sceHttpAddRequestHeader(request_id,"Range",range,0);
        if(rc<0) goto done;
    }
    rc=sceHttpSendRequest(request_id,NULL,0);
    if(rc<0) goto done;
    rc=sceHttpGetStatusCode(request_id,&status);
    if(rc<0) goto done;
    if(status==206 && range) {
        uint64_t got_first=0,got_last=0,got_total=0;
        unsigned long long want_first=0,want_last=0;
        rc=sceHttpGetAllResponseHeaders(request_id,&headers,&header_size);
        if(rc<0 || !headers ||
           header_content_range(headers,&got_first,&got_last,&got_total)<0 ||
           sscanf(range,"bytes=%llu-%llu",&want_first,&want_last)!=2 ||
           got_first!=(uint64_t)want_first || got_last!=(uint64_t)want_last) {
            rc=-1;goto done;
        }
        if(content_len) *content_len=got_total;
    }

    if(method==ORBIS_METHOD_HEAD) {
        if(status<200 || status>=300) { rc=-status; goto done; }
        rc=sceHttpGetResponseContentLength(request_id,&content_len_type,&response_len);
        if(rc==0 && response_len>0) {
            if(content_len) *content_len=(uint64_t)response_len;
            rc=0;
            goto done;
        }
        /* HEAD can be unsupported or omit its length. Retry with a one-byte
           range and read the complete object size from Content-Range. */
        rc=-1;
        goto done;
    }
    if(range && status!=206) { rc=-status; goto done; }
    if(!range && (status<200 || status>=300)) { rc=-status; goto done; }
    rc=sceHttpGetResponseContentLength(request_id,&content_len_type,&response_len);
    if(rc<0) goto done;
    while(total<out_len) {
        uint32_t want=out_len-total;
        int32_t got=sceHttpReadData(request_id,out+total,want);
        if(got<0) { rc=got; goto done; }
        if(got==0) break;
        if((uint32_t)got>want) { rc=-1; goto done; }
        total+=(uint32_t)got;
    }
    if(range && total!=out_len) { rc=-1; goto done; }
    rc=(int32_t)total;
done:
    smarttube_boot_log("[AVPLAYER HTTP] range cleanup begin rc=%d request=%d connection=%d template=%d bytes=%u",
        rc,request_id,conn_id,template_id,total); fflush(stderr);
    /* sceHttpGetAllResponseHeaders returns request-owned storage. Keep it
       alive until sceHttpDeleteRequest releases it; libc free() can crash PS4. */
    if(headers) {
        smarttube_boot_log("[AVPLAYER HTTP] range response headers retained until request deletion");
        fflush(stderr);
        headers=NULL;
    }
    if(request_id>=0) {
        int32_t abort_rc=sceHttpAbortRequest(request_id);
        smarttube_boot_log("[AVPLAYER HTTP] range abort request=%d rc=%d",request_id,abort_rc); fflush(stderr);
        { int32_t delete_rc=sceHttpDeleteRequest(request_id); smarttube_boot_log("[AVPLAYER HTTP] range delete request=%d rc=%d",request_id,delete_rc); fflush(stderr); }
    }
    if(conn_id>=0) { int32_t delete_rc=sceHttpDeleteConnection(conn_id); smarttube_boot_log("[AVPLAYER HTTP] range delete connection=%d rc=%d",conn_id,delete_rc); fflush(stderr); }
    if(template_id>=0) { int32_t delete_rc=sceHttpDeleteTemplate(template_id); smarttube_boot_log("[AVPLAYER HTTP] range delete template=%d rc=%d",template_id,delete_rc); fflush(stderr); }
    smarttube_boot_log("[AVPLAYER HTTP] range cleanup complete rc=%d bytes=%u",rc,total); fflush(stderr);
    return rc;
}

static int32_t avplayer_http_probe_range(const char *url,uint64_t *size)
{
    int32_t template_id=-1,conn_id=-1,request_id=-1;
    int32_t rc=-1,status=0;
    size_t header_size=0;
    char *headers=NULL;
    uint8_t probe;
    uint64_t total_size=0;
    smarttube_boot_log("[AVPLAYER HTTP] size probe GET Range bytes=0-0 begin url_bytes=%u",url?(unsigned)strlen(url):0u); fflush(stderr);
    if(size) *size=0;
    rc=ssl_stage_init(); if(rc<0) { smarttube_boot_log("[AVPLAYER HTTP] SSL init failed rc=%d",rc); fflush(stderr); return rc; }
    rc=http_stage_init(); if(rc<0) return rc;
    template_id=sceHttpCreateTemplate(g_http_id,"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",ORBIS_HTTP_VERSION_1_1,1);
    if(template_id<0) { rc=template_id; goto done; }
    rc=sceHttpSetConnectTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US); if(rc<0) goto done;
    rc=sceHttpSetRecvTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US); if(rc<0) goto done;
    rc=sceHttpSetAutoRedirect(template_id,1); if(rc<0) goto done;
    conn_id=sceHttpCreateConnectionWithURL(template_id,url,0); if(conn_id<0) { rc=conn_id; goto done; }
    request_id=sceHttpCreateRequestWithURL(conn_id,ORBIS_METHOD_GET,url,0); if(request_id<0) { rc=request_id; goto done; }
    rc=sceHttpAddRequestHeader(request_id,"User-Agent","Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36",0); if(rc<0) goto done;
    rc=sceHttpAddRequestHeader(request_id,"Accept","*/*",0); if(rc<0) goto done;
    rc=sceHttpAddRequestHeader(request_id,"Accept-Encoding","identity",0); if(rc<0) goto done;
    rc=sceHttpAddRequestHeader(request_id,"Range","bytes=0-0",0); if(rc<0) goto done;
    rc=sceHttpSendRequest(request_id,NULL,0); if(rc<0) goto done;
    rc=sceHttpGetStatusCode(request_id,&status); if(rc<0) goto done;
    smarttube_boot_log("[AVPLAYER HTTP] size probe response status=%d",status); fflush(stderr);
    if(status!=206) { rc=-status; goto done; }
    {
        uint64_t first=0,last=0;
        rc=sceHttpGetAllResponseHeaders(request_id,&headers,&header_size);
        if(rc<0 || !headers ||
           header_content_range(headers,&first,&last,&total_size)<0 ||
           first!=0 || last!=0) { rc=-1; goto done; }
    }
    rc=sceHttpReadData(request_id,&probe,1);
    if(rc!=1) { if(rc>=0) rc=-1; goto done; }
    if(total_size==0) { rc=-1; goto done; }
    if(size) *size=total_size;
    rc=0;
done:
    smarttube_boot_log("[AVPLAYER HTTP] size probe finish rc=%d total_size=%llu request=%d connection=%d template=%d",
        rc,(unsigned long long)total_size,request_id,conn_id,template_id); fflush(stderr);
    /* Response-header memory is owned by request_id; deletion below releases it. */
    if(headers) {
        smarttube_boot_log("[AVPLAYER HTTP] size probe headers retained until request deletion bytes=%u",
            (unsigned)header_size); fflush(stderr);
        headers=NULL;
    }
    if(request_id>=0) {
        int32_t abort_rc=sceHttpAbortRequest(request_id);
        smarttube_boot_log("[AVPLAYER HTTP] size probe abort request=%d rc=%d",request_id,abort_rc); fflush(stderr);
        { int32_t delete_rc=sceHttpDeleteRequest(request_id); smarttube_boot_log("[AVPLAYER HTTP] size probe delete request=%d rc=%d",request_id,delete_rc); fflush(stderr); }
    }
    if(conn_id>=0) { int32_t delete_rc=sceHttpDeleteConnection(conn_id); smarttube_boot_log("[AVPLAYER HTTP] size probe delete connection=%d rc=%d",conn_id,delete_rc); fflush(stderr); }
    if(template_id>=0) { int32_t delete_rc=sceHttpDeleteTemplate(template_id); smarttube_boot_log("[AVPLAYER HTTP] size probe delete template=%d rc=%d",template_id,delete_rc); fflush(stderr); }
    smarttube_boot_log("[AVPLAYER HTTP] size probe cleanup complete rc=%d total_size=%llu",
        rc,(unsigned long long)total_size); fflush(stderr);
    return rc;
}

int32_t smarttube_avplayer_http_open(smarttube_avplayer_http_file_t *file,
                                     const char *url)
{
    uint64_t size=0;
    int32_t rc;
    smarttube_boot_log("[AVPLAYER HTTP] open begin file=%p url_bytes=%u",file,url?(unsigned)strlen(url):0u); fflush(stderr);
    if(!file || !url) { smarttube_boot_log("[AVPLAYER HTTP] open reject null file/url"); fflush(stderr); return -1; }
    if(strlen(url)>=sizeof(file->url)) { smarttube_boot_log("[AVPLAYER HTTP] open reject URL too long"); fflush(stderr); return -1; }
    memset(file,0,sizeof(*file));
    smarttube_boot_log("[AVPLAYER HTTP] open state initialized"); fflush(stderr);
    if(strncmp(url,"https://",8)!=0 && strncmp(url,"http://",7)!=0) { smarttube_boot_log("[AVPLAYER HTTP] open reject unsupported scheme"); fflush(stderr); return -1; }
    (void)snprintf(file->url,sizeof(file->url),"%s",url);
    smarttube_boot_log("[AVPLAYER HTTP] open URL copied bytes=%u", (unsigned)strlen(file->url)); fflush(stderr);

    rc=avplayer_http_worker_start();
    if(rc<0) { smarttube_boot_log("[AVPLAYER HTTP] range worker unavailable rc=%d",rc); fflush(stderr); return rc; }

    /* Probe with GET Range: bytes=0-0, never HEAD. Some media CDNs reject
       HEAD even when their normal ranged GET endpoint is accessible. */
    smarttube_boot_log("[AVPLAYER HTTP] open calling size probe"); fflush(stderr);
    rc=avplayer_http_probe_range(file->url,&size);
    smarttube_boot_log("[AVPLAYER HTTP] open size probe returned rc=%d size=%llu",
        rc,(unsigned long long)size); fflush(stderr);
    if(rc<0 || size==0) {
        file->url[0]='\0';
        smarttube_boot_log("[AVPLAYER HTTP] open failure state cleared rc=%d",rc); fflush(stderr);
        return rc<0?rc:-1;
    }
    file->size=size;
    smarttube_boot_log("[AVPLAYER HTTP] open size stored size=%llu",(unsigned long long)file->size); fflush(stderr);
    file->opened=1;
    smarttube_boot_log("[AVPLAYER HTTP] open flag set opened=%d size=%llu",file->opened,(unsigned long long)file->size); fflush(stderr);
    smarttube_boot_log("[AVPLAYER HTTP] open complete size=%llu",(unsigned long long)file->size); fflush(stderr);
    return 0;
}

int32_t smarttube_avplayer_http_read(smarttube_avplayer_http_file_t *file,
                                     uint8_t *buffer,uint64_t offset,
                                     uint32_t length)
{
    char range[96];
    uint64_t end,total_size=0;
    int32_t rc;
    if(!file || !file->opened || !buffer) {
        smarttube_boot_log("[AVPLAYER HTTP] read invalid state file=%p opened=%d buffer=%p",file,file?file->opened:0,buffer); fflush(stderr);
        return -1;
    }
    if(length==0) return 0;
    if(length>(uint32_t)INT32_MAX) return -1;
    if(offset>=file->size) {
        smarttube_boot_log("[AVPLAYER HTTP] read EOF offset=%llu size=%llu",(unsigned long long)offset,(unsigned long long)file->size); fflush(stderr);
        return 0;
    }
    if((uint64_t)length>file->size-offset) length=(uint32_t)(file->size-offset);
    if(length==0 || (uint64_t)length>file->size-offset) return -1;
    end=offset+(uint64_t)length-1u;
    (void)snprintf(range,sizeof(range),"bytes=%llu-%llu",
                   (unsigned long long)offset,(unsigned long long)end);
    smarttube_boot_log("[AVPLAYER HTTP] read begin range=%s offset=%llu length=%u size=%llu",
        range,(unsigned long long)offset,length,(unsigned long long)file->size); fflush(stderr);
    rc=avplayer_http_read_on_worker(file->url,range,buffer,length,&total_size);
    smarttube_boot_log("[AVPLAYER HTTP] read complete range=%s rc=%d total_size=%llu",
        range,rc,(unsigned long long)total_size); fflush(stderr);
    if(rc>=0 && total_size!=file->size) return -1;
    if(rc>(int32_t)length) return -1;
    return rc;
}

uint64_t smarttube_avplayer_http_size(const smarttube_avplayer_http_file_t *file)
{
    return file && file->opened ? file->size : 0;
}

int32_t smarttube_avplayer_http_close(smarttube_avplayer_http_file_t *file)
{
    if(!file) return -1;
    file->opened=0;
    file->size=0;
    file->url[0]='\0';
    return 0;
}

void smarttube_http_transport_shutdown(void)
{
    if(__atomic_load_n(&g_avplayer_http_worker_state,__ATOMIC_ACQUIRE)==1) {
        __atomic_store_n(&g_avplayer_http_worker_stop,1,__ATOMIC_RELEASE);
        (void)scePthreadJoin(g_avplayer_http_worker_thread,NULL);
        __atomic_store_n(&g_avplayer_http_worker_stop,0,__ATOMIC_RELEASE);
        __atomic_store_n(&g_avplayer_http_job_state,0,__ATOMIC_RELEASE);
        __atomic_store_n(&g_avplayer_http_job_lock,0,__ATOMIC_RELEASE);
    }
    memset(g_youtube_visitor_data,0,sizeof(g_youtube_visitor_data));
    g_youtube_visitor_data_loaded=0;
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

typedef struct release_http_stream {
    int32_t request_id;
    int32_t last_error;
} release_http_stream_t;

static int release_http_stream_read(void *context, uint8_t *buffer,
                                    size_t capacity, size_t *read_size) {
    release_http_stream_t *stream = (release_http_stream_t *)context;
    int32_t got;
    if (!stream || stream->request_id < 0 || !buffer || !read_size ||
        capacity == 0 || capacity > 4096u) return -1;
    got = sceHttpReadData(stream->request_id, buffer, (uint32_t)capacity);
    if (got < 0) { stream->last_error = got; return -1; }
    if ((size_t)got > capacity) return -1;
    *read_size = (size_t)got;
    return 0;
}

static void release_stage_set(char *out, size_t cap, const char *stage) {
    if (out && cap) (void)snprintf(out, cap, "%s", stage);
}

int32_t smarttube_release_asset_http_download(const char *url,
                                               uint64_t expected_size,
                                               const char expected_sha256[65],
                                               const st_update_sink_t *sink,
                                               st_update_progress_fn progress_fn,
                                               void *progress_context,
                                               char *failure_stage,
                                               size_t failure_stage_cap) {
    char current_url[ST_RELEASE_URL_CAP];
    int hop;
    int32_t result = -1;
    release_stage_set(failure_stage, failure_stage_cap, "VALIDATE");
    if (!url || strlen(url) >= sizeof(current_url) ||
        !st_release_asset_url_allowed(url) || expected_size == 0 ||
        !sink || !sink->write || !sink->commit) return -1;
    strcpy(current_url, url);
    release_stage_set(failure_stage, failure_stage_cap, "TLS_INIT");
    result = ssl_stage_init();
    if (result < 0) return result;
    release_stage_set(failure_stage, failure_stage_cap, "HTTP_INIT");
    result = http_stage_init();
    if (result < 0) return result;

    for (hop = 0; hop < 4; ++hop) {
        int32_t template_id = -1, conn_id = -1, request_id = -1;
        int32_t rc = -1, status = 0, content_len_type = 0;
        size_t response_len_native = 0, header_size = 0;
        uint64_t response_len = 0;
        char *headers = NULL;
        release_http_stream_t stream;
        if (hop > 0 && !st_release_asset_url_allowed(current_url)) {
            result = -1;
            break;
        }
        release_stage_set(failure_stage, failure_stage_cap, "TEMPLATE");
        template_id = sceHttpCreateTemplate(g_http_id, FEED_USER_AGENT,
                                              ORBIS_HTTP_VERSION_1_1, 1);
        if (template_id < 0) { result = template_id; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "CONNECT_TO");
        rc = sceHttpSetConnectTimeOut(template_id, AVPLAYER_HTTP_TIMEOUT_US);
        if (rc < 0) { result = rc; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "RECV_TO");
        rc = sceHttpSetRecvTimeOut(template_id, AVPLAYER_HTTP_TIMEOUT_US);
        if (rc < 0) { result = rc; goto release_asset_done; }
        /* Keep certificate verification enabled and explicitly request SNI.
           OpenOrbis templates default to SNI on some firmware revisions, but
           enabling it here makes the GitHub CDN host name unambiguous. */
        /* Keep the PS4's standard verified HTTPS policy: verify the server,
           hostname, trusted CA and SNI. Do not force certificate validity-date
           checks here; some PS4 firmware/RTC configurations reject GitHub's
           release CDN despite a valid verified chain. The default 0xA5 policy
           retains peer, name, CA and SNI verification. */
        release_stage_set(failure_stage, failure_stage_cap, "TLS_OPTION");
        rc = sceHttpsEnableOption(template_id, 0xA5u);
        if (rc < 0) { result = rc; goto release_asset_done; }
        /* Redirects are handled manually below so every HTTPS destination is
           checked against the strict release-asset host allowlist. */
        release_stage_set(failure_stage, failure_stage_cap, "REDIR_OFF");
        rc = sceHttpSetAutoRedirect(template_id, 0);
        if (rc < 0) { result = rc; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "CONNECT");
        conn_id = sceHttpCreateConnectionWithURL(template_id, current_url, 0);
        if (conn_id < 0) { result = conn_id; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "REQUEST");
        request_id = sceHttpCreateRequestWithURL(conn_id, ORBIS_METHOD_GET,
                                                  current_url, 0);
        if (request_id < 0) { result = request_id; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "HEADER");
        rc = sceHttpAddRequestHeader(request_id, "User-Agent", FEED_USER_AGENT, 0);
        if (rc < 0) { result = rc; goto release_asset_done; }
        rc = sceHttpAddRequestHeader(request_id, "Accept", "application/octet-stream", 0);
        if (rc < 0) { result = rc; goto release_asset_done; }
        rc = sceHttpAddRequestHeader(request_id, "Accept-Encoding", "identity", 0);
        if (rc < 0) { result = rc; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "SEND");
        rc = sceHttpSendRequest(request_id, NULL, 0);
        if (rc < 0) { result = rc; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "STATUS");
        rc = sceHttpGetStatusCode(request_id, &status);
        if (rc < 0) { result = rc; goto release_asset_done; }

        if (status == 301 || status == 302 || status == 303 ||
            status == 307 || status == 308) {
            char redirect[ST_RELEASE_URL_CAP];
            release_stage_set(failure_stage, failure_stage_cap, "REDIR_HDR");
            rc = sceHttpGetAllResponseHeaders(request_id, &headers, &header_size);
            if (rc < 0) { result = rc; goto release_asset_done; }
            release_stage_set(failure_stage, failure_stage_cap, "REDIR_CHECK");
            if (!headers || !st_release_redirect_location(headers, header_size,
                                               redirect, sizeof(redirect))) {
                result = -1;
                goto release_asset_done;
            }
            if (hop >= 3) { result = -1; goto release_asset_done; }
            fprintf(stderr, "[UPDATE HTTP] redirect %d status=%d from=%s to=%s\n",
                    hop + 1, status, current_url, redirect);
            strcpy(current_url, redirect);
            result = 0;
            goto release_asset_done;
        }
        if (status != 200) { result = -status; goto release_asset_done; }
        release_stage_set(failure_stage, failure_stage_cap, "LENGTH");
        rc = sceHttpGetResponseContentLength(request_id, &content_len_type,
                                              &response_len_native);
        if (rc < 0) {
            result = rc;
            goto release_asset_done;
        }
        /* GitHub's CDN may use chunked transfer or omit Content-Length.
           Only compare the header length when the PS4 HTTP API says it is
           present. The verified stream reader still enforces exact byte
           count, rejects trailing bytes, and checks the release SHA-256. */
        if (content_len_type == ST_HTTP_CONTENTLEN_EXIST) {
            response_len = (uint64_t)response_len_native;
            if (response_len != expected_size) {
                result = -1;
                goto release_asset_done;
            }
        } else if (content_len_type != ST_HTTP_CONTENTLEN_NOT_FOUND &&
                   content_len_type != ST_HTTP_CONTENTLEN_CHUNK_ENC) {
            result = -1;
            goto release_asset_done;
        }
        release_stage_set(failure_stage, failure_stage_cap, "STREAM");
        stream.request_id = request_id;
        stream.last_error = 0;
        result = st_update_download_verified(release_http_stream_read, &stream,
                                             sink, expected_size,
                                             expected_sha256, progress_fn,
                                             progress_context);
        if (result < 0 && stream.last_error < 0) result = stream.last_error;
        if (result == 0) release_stage_set(failure_stage, failure_stage_cap, "VERIFY");
        if (result == 1) release_stage_set(failure_stage, failure_stage_cap, "COMPLETE");
        goto release_asset_done;

release_asset_done:
        if (result < 0) {
            fprintf(stderr, "[UPDATE HTTP] failed rc=0x%08X status=%d url=%s\n",
                    (uint32_t)result, status, current_url);
        }
        if (headers) { free(headers); headers = NULL; }
        if (request_id >= 0) (void)sceHttpDeleteRequest(request_id);
        if (conn_id >= 0) (void)sceHttpDeleteConnection(conn_id);
        if (template_id >= 0) (void)sceHttpDeleteTemplate(template_id);
        if (result != 0 || status == 200) break;
    }
    return result;
}

static int decode_visitor_data_value(const char *p,char *out,size_t cap)
{
    size_t n=0;
    if(!p||*p!='"'||!out||cap<2)return -1;
    p++;
    while(*p&&*p!='"') {
        unsigned char c=(unsigned char)*p++;
        if(c=='\\\\') {
            unsigned value=0,i;
            if(*p=='u') {
                p++;
                for(i=0;i<4;i++) {
                    unsigned char h=(unsigned char)*p++;
                    if(h>='0'&&h<='9')value=(value<<4)+(h-'0');
                    else if(h>='a'&&h<='f')value=(value<<4)+(h-'a'+10);
                    else if(h>='A'&&h<='F')value=(value<<4)+(h-'A'+10);
                    else return -1;
                }
                if(value>0x7f)return -1;
                c=(unsigned char)value;
            } else if(*p=='\\\\'||*p=='/'||*p=='"')c=(unsigned char)*p++;
            else return -1;
        }
        if(n+1>=cap)return -1;
        out[n++]=(char)c;
    }
    if(*p!='"'||n==0)return -1;
    out[n]=0;
    return 0;
}

static int32_t fetch_youtube_visitor_id(char *out,size_t cap,
                                                int32_t *http_status,
                                                size_t *response_bytes,
                                                int *visitor_found)
{
    static const char endpoint[] =
        "https://youtubei.googleapis.com/youtubei/v1/visitor_id?prettyPrint=false";
    static const char request_body[] =
        "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\","
        "\"clientVersion\":\"1.61.48\",\"deviceMake\":\"Oculus\","
        "\"deviceModel\":\"Quest 3\",\"osName\":\"Android\","
        "\"osVersion\":\"12L\"}}}";
    static const char user_agent[] =
        "com.google.android.youtube/1.61.48 (Linux; U; Android 12L; en_US; Quest 3 Build/SQ3A.220705.003)";
    int32_t tid=-1,cid=-1,rid=-1,rc=-1,status=0;
    char response[8192];
    size_t total=0;
    const char *context,*visitor,*value;
    int extracted=0;
    if(http_status)*http_status=0;
    if(response_bytes)*response_bytes=0;
    if(visitor_found)*visitor_found=0;
    if(!out||cap<8)return -1;
    out[0]=0;
    tid=sceHttpCreateTemplate(g_http_id,user_agent,ORBIS_HTTP_VERSION_1_1,1);
    if(tid<0){rc=tid;goto visitor_done;}
    rc=sceHttpSetConnectTimeOut(tid,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0)goto visitor_done;
    rc=sceHttpSetRecvTimeOut(tid,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0)goto visitor_done;
    rc=sceHttpSetAutoRedirect(tid,0);
    if(rc<0)goto visitor_done;
    cid=sceHttpCreateConnectionWithURL(tid,endpoint,0);
    if(cid<0){rc=cid;goto visitor_done;}
    rid=sceHttpCreateRequestWithURL(cid,ORBIS_METHOD_POST,endpoint,
                                    (uint64_t)(sizeof(request_body)-1u));
    if(rid<0){rc=rid;goto visitor_done;}
    rc=sceHttpAddRequestHeader(rid,"Accept","application/json",0);
    if(rc<0)goto visitor_done;
    rc=sceHttpAddRequestHeader(rid,"Content-Type","application/json",0);
    if(rc<0)goto visitor_done;
    rc=sceHttpAddRequestHeader(rid,"User-Agent",user_agent,0);
    if(rc<0)goto visitor_done;
    rc=sceHttpAddRequestHeader(rid,"X-YouTube-Client-Name","28",0);
    if(rc<0)goto visitor_done;
    rc=sceHttpAddRequestHeader(rid,"X-YouTube-Client-Version","1.61.48",0);
    if(rc<0)goto visitor_done;
    rc=sceHttpAddRequestHeader(rid,"Accept-Encoding","identity",0);
    if(rc<0)goto visitor_done;
    rc=sceHttpSendRequest(rid,request_body,sizeof(request_body)-1u);
    if(rc<0)goto visitor_done;
    rc=sceHttpGetStatusCode(rid,&status);
    if(rc<0)goto visitor_done;
    if(http_status)*http_status=status;
    if(status!=200){rc=-status;goto visitor_done;}
    for(;;) {
        int32_t got=sceHttpReadData(rid,response+total,
                                    (uint32_t)(sizeof(response)-1u-total));
        if(got<0){rc=got;goto visitor_done;}
        if(got==0)break;
        if((size_t)got>sizeof(response)-1u-total){rc=-1;goto visitor_done;}
        total+=(size_t)got;
        if(total==sizeof(response)-1u){rc=-1;goto visitor_done;}
    }
    response[total]=0;
    if(response_bytes)*response_bytes=total;
    context=strstr(response,"\"responseContext\"");
    if(context) {
        visitor=strstr(context,"\"visitorData\"");
        if(visitor && (size_t)(visitor-response)<total) {
            value=strchr(visitor,':');
            if(value) {
                value++;
                while(*value==' '||*value=='\t'||*value=='\r'||*value=='\n')value++;
                if(decode_visitor_data_value(value,out,cap)==0)extracted=1;
            }
        }
    }
    if(visitor_found)*visitor_found=extracted;
    rc=extracted?0:-2;
visitor_done:
    smarttube_boot_log("[STREAM] visitorData endpoint status=%d transport_rc=%d response_bytes=%u extracted=%d",
        status,rc,(unsigned)total,extracted);
    if(rid>=0)(void)sceHttpDeleteRequest(rid);
    if(cid>=0)(void)sceHttpDeleteConnection(cid);
    if(tid>=0)(void)sceHttpDeleteTemplate(tid);
    return rc;
}

int32_t smarttube_youtube_visitor_data(char *out,size_t cap)
{
    int32_t rc;
    if(!out||cap<2)return -1;
    out[0]=0;
    if(g_youtube_visitor_data_loaded) {
        if(!g_youtube_visitor_data[0])return -1;
        if(strlen(g_youtube_visitor_data)>=cap)return -1;
        strcpy(out,g_youtube_visitor_data);
        return 0;
    }
    rc=ssl_stage_init();if(rc<0)return rc;
    rc=http_stage_init();if(rc<0)return rc;
    { int32_t status=0; size_t bytes=0; int found=0;
      rc=fetch_youtube_visitor_id(g_youtube_visitor_data,sizeof(g_youtube_visitor_data),&status,&bytes,&found); }
    g_youtube_visitor_data_loaded=1;
    if(rc<0||!g_youtube_visitor_data[0]) {
        g_youtube_visitor_data[0]=0;
        smarttube_boot_log("[STREAM] visitorData fetch failed rc=%d",rc);
        return rc<0?rc:-1;
    }
    smarttube_boot_log("[STREAM] visitorData fetched and cached in memory length=%u",(unsigned)strlen(g_youtube_visitor_data));
    if(strlen(g_youtube_visitor_data)>=cap)return -1;
    strcpy(out,g_youtube_visitor_data);
    return 0;
}
/* Public InnerTube player response. Client identity and User-Agent must match
   the client context in the POST body; Android VR may use account/visitor headers. */
int32_t smarttube_youtube_player_http_post(const char *body,const char *client_name,
                                            const char *client_version,const char *user_agent,
                                            const char *visitor_id,
                                            char *out,size_t out_cap,size_t *out_size,
                                            int32_t *http_status)
{
    static const char endpoint[]="https://youtubei.googleapis.com/youtubei/v1/player?prettyPrint=false";
    const char *client_id="28";
    int32_t template_id=-1,conn_id=-1,request_id=-1,rc=-1,status=0;
    size_t total=0;
    char chunk[4096],visitor_fetched[512]={0};
    const char *visitor_to_send=visitor_id;
    if(out_size)*out_size=0;
    if(http_status)*http_status=0;
    if(!body||!client_name||!client_version||!user_agent||!out||out_cap<2||!out_size||!http_status)return -1;
    if(strcmp(client_name,"ANDROID_VR")==0)client_id="28";
    else if(strcmp(client_name,"ANDROID")==0)client_id="3";
    else if(strcmp(client_name,"ANDROID_TESTSUITE")==0)client_id="30";
    else if(strcmp(client_name,"MWEB")==0)client_id="2";
    else if(strcmp(client_name,"IOS")==0)client_id="5";
    else if(strcmp(client_name,"TVHTML5_SIMPLY_EMBEDDED_PLAYER")==0)client_id="85";
    else if(strcmp(client_name,"WEB_EMBEDDED_PLAYER")==0)client_id="1";
    else return -1;
    if(g_http_id<0){rc=ssl_stage_init();if(rc<0)return rc;rc=http_stage_init();if(rc<0)return rc;}
    if(!visitor_to_send||!visitor_to_send[0]) {
        if(smarttube_youtube_visitor_data(visitor_fetched,sizeof(visitor_fetched))==0)
            visitor_to_send=visitor_fetched;
    }
    template_id=sceHttpCreateTemplate(g_http_id,user_agent,ORBIS_HTTP_VERSION_1_1,1);
    if(template_id<0){rc=template_id;goto player_post_done;}
    rc=sceHttpSetConnectTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);if(rc<0)goto player_post_done;
    rc=sceHttpSetRecvTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);if(rc<0)goto player_post_done;
    rc=sceHttpSetAutoRedirect(template_id,0);if(rc<0)goto player_post_done;
    conn_id=sceHttpCreateConnectionWithURL(template_id,endpoint,0);
    if(conn_id<0){rc=conn_id;goto player_post_done;}
    request_id=sceHttpCreateRequestWithURL(conn_id,ORBIS_METHOD_POST,endpoint,(uint64_t)strlen(body));
    if(request_id<0){rc=request_id;goto player_post_done;}
    rc=sceHttpAddRequestHeader(request_id,"Accept","application/json",0);if(rc<0)goto player_post_done;
    rc=sceHttpAddRequestHeader(request_id,"Content-Type","application/json",0);if(rc<0)goto player_post_done;
    /* Explicitly mirror the template UA so the HTTP request identity exactly
       matches the InnerTube client context (not just the connection template). */
    rc=sceHttpAddRequestHeader(request_id,"User-Agent",user_agent,0);if(rc<0)goto player_post_done;
    rc=sceHttpAddRequestHeader(request_id,"Origin","https://www.youtube.com",0);if(rc<0)goto player_post_done;
    rc=sceHttpAddRequestHeader(request_id,"Referer","https://www.youtube.com/",0);if(rc<0)goto player_post_done;
    rc=sceHttpAddRequestHeader(request_id,"X-YouTube-Client-Name",client_id,0);if(rc<0)goto player_post_done;
    rc=sceHttpAddRequestHeader(request_id,"X-YouTube-Client-Version",client_version,0);if(rc<0)goto player_post_done;
    if(visitor_to_send&&visitor_to_send[0]) {
        rc=sceHttpAddRequestHeader(request_id,"X-Goog-Visitor-Id",visitor_to_send,0);if(rc<0)goto player_post_done;
    }
    rc=sceHttpAddRequestHeader(request_id,"Accept-Encoding","identity",0);if(rc<0)goto player_post_done;
    rc=sceHttpSendRequest(request_id,body,strlen(body));if(rc<0)goto player_post_done;
    rc=sceHttpGetStatusCode(request_id,&status);if(rc<0)goto player_post_done;
    *http_status=status;
    /* Read bounded HTTP error bodies for resolver diagnostics. */
    for(;;){
        int32_t got=sceHttpReadData(request_id,chunk,sizeof(chunk));
        if(got<0){rc=got;goto player_post_done;}
        if(got==0)break;
        if((size_t)got>out_cap-1-total){rc=-1;goto player_post_done;}
        memcpy(out+total,chunk,(size_t)got);total+=(size_t)got;
    }
    out[total]='\0';*out_size=total;rc=(status==200)?0:-status;
player_post_done:
    if(request_id>=0)(void)sceHttpDeleteRequest(request_id);
    if(conn_id>=0)(void)sceHttpDeleteConnection(conn_id);
    if(template_id>=0)(void)sceHttpDeleteTemplate(template_id);
    return rc;
}

/* Bounded POST used only for Google's official device authorization/token
   endpoints. No redirects are followed and the response is caller-owned. */
int32_t smarttube_oauth_http_post(const char *url,const char *body,
                                  char *out,size_t out_cap,size_t *out_size,
                                  int32_t *http_status)
{
    int32_t template_id=-1,conn_id=-1,request_id=-1,rc=-1,status=0;
    size_t total=0;
    char chunk[2048];
    if(out_size)*out_size=0;
    if(http_status)*http_status=0;
    if(!url||!body||!out||out_cap<2||!out_size||!http_status)
        return -1;
    if(g_http_id<0){
        rc=ssl_stage_init();if(rc<0)return rc;
        rc=http_stage_init();if(rc<0)return rc;
    }
    if(strcmp(url,"https://oauth2.googleapis.com/device/code")!=0 &&
       strcmp(url,"https://oauth2.googleapis.com/token")!=0) return -1;
    template_id=sceHttpCreateTemplate(g_http_id,FEED_USER_AGENT,ORBIS_HTTP_VERSION_1_1,1);
    if(template_id<0){rc=template_id;goto oauth_post_done;}
    rc=sceHttpSetConnectTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0)goto oauth_post_done;
    rc=sceHttpSetRecvTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);
    if(rc<0)goto oauth_post_done;
    rc=sceHttpSetAutoRedirect(template_id,0);
    if(rc<0)goto oauth_post_done;
    conn_id=sceHttpCreateConnectionWithURL(template_id,url,0);
    if(conn_id<0){rc=conn_id;goto oauth_post_done;}
    request_id=sceHttpCreateRequestWithURL(conn_id,ORBIS_METHOD_POST,url,
                                             (uint64_t)strlen(body));
    if(request_id<0){rc=request_id;goto oauth_post_done;}
    rc=sceHttpAddRequestHeader(request_id,"Accept","application/json",0);
    if(rc<0)goto oauth_post_done;
    rc=sceHttpAddRequestHeader(request_id,"Content-Type",
                               "application/x-www-form-urlencoded",0);
    if(rc<0)goto oauth_post_done;
    rc=sceHttpAddRequestHeader(request_id,"Accept-Encoding","identity",0);
    if(rc<0)goto oauth_post_done;
    rc=sceHttpSendRequest(request_id,body,strlen(body));
    if(rc<0)goto oauth_post_done;
    rc=sceHttpGetStatusCode(request_id,&status);
    if(rc<0)goto oauth_post_done;
    *http_status=status;
    for(;;){
        int32_t got=sceHttpReadData(request_id,chunk,sizeof(chunk));
        if(got<0){rc=got;goto oauth_post_done;}
        if(got==0)break;
        if((size_t)got>out_cap-1-total){rc=-1;goto oauth_post_done;}
        memcpy(out+total,chunk,(size_t)got);total+=(size_t)got;
    }
    out[total]='\0';*out_size=total;rc=0;
oauth_post_done:
    if(request_id>=0)(void)sceHttpDeleteRequest(request_id);
    if(conn_id>=0)(void)sceHttpDeleteConnection(conn_id);
    if(template_id>=0)(void)sceHttpDeleteTemplate(template_id);
    return rc;
}

 
/* Authenticated read-only YouTube Data API GET. The URL is deliberately
   restricted to channels?part=snippet&mine=true; redirects are disabled. */
int32_t smarttube_youtube_api_http_get(const char *url,const char *bearer_token,
                                      char *out,size_t out_cap,size_t *out_size,
                                      int32_t *http_status)
{
    int32_t template_id=-1,conn_id=-1,request_id=-1,rc=-1,status=0;
    size_t total=0,token_len;
    char chunk[2048],auth[4200];
    if(out_size)*out_size=0;
    if(http_status)*http_status=0;
    if(!url||!bearer_token||!out||out_cap<2||!out_size||!http_status)return -1;
    if(strcmp(url,"https://www.googleapis.com/youtube/v3/channels?part=snippet&mine=true")!=0)return -1;
    token_len=strlen(bearer_token);
    if(token_len==0||token_len>4000)return -1;
    {size_t i;for(i=0;i<token_len;i++){unsigned char ch=(unsigned char)bearer_token[i];
      if(!((ch>='A'&&ch<='Z')||(ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||
           ch=='-'||ch=='_'||ch=='.'||ch=='~'||ch=='+'||ch=='/'||ch=='='))return -1;}}
    if(g_http_id<0){rc=ssl_stage_init();if(rc<0)return rc;rc=http_stage_init();if(rc<0)return rc;}
    template_id=sceHttpCreateTemplate(g_http_id,FEED_USER_AGENT,ORBIS_HTTP_VERSION_1_1,1);
    if(template_id<0){rc=template_id;goto youtube_api_done;}
    rc=sceHttpSetConnectTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);if(rc<0)goto youtube_api_done;
    rc=sceHttpSetRecvTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);if(rc<0)goto youtube_api_done;
    rc=sceHttpSetAutoRedirect(template_id,0);if(rc<0)goto youtube_api_done;
    conn_id=sceHttpCreateConnectionWithURL(template_id,url,0);
    if(conn_id<0){rc=conn_id;goto youtube_api_done;}
    request_id=sceHttpCreateRequestWithURL(conn_id,ORBIS_METHOD_GET,url,0);
    if(request_id<0){rc=request_id;goto youtube_api_done;}
    rc=sceHttpAddRequestHeader(request_id,"Accept","application/json",0);if(rc<0)goto youtube_api_done;
    rc=sceHttpAddRequestHeader(request_id,"Accept-Encoding","identity",0);if(rc<0)goto youtube_api_done;
    (void)snprintf(auth,sizeof(auth),"Bearer %s",bearer_token);
    rc=sceHttpAddRequestHeader(request_id,"Authorization",auth,0);memset(auth,0,sizeof(auth));
    if(rc<0)goto youtube_api_done;
    rc=sceHttpSendRequest(request_id,NULL,0);if(rc<0)goto youtube_api_done;
    rc=sceHttpGetStatusCode(request_id,&status);if(rc<0)goto youtube_api_done;
    *http_status=status;
    if(status!=200){rc=-status;goto youtube_api_done;}
    for(;;){
        int32_t got=sceHttpReadData(request_id,chunk,sizeof(chunk));
        if(got<0){rc=got;goto youtube_api_done;}
        if(got==0)break;
        if((size_t)got>out_cap-1-total){rc=-1;goto youtube_api_done;}
        memcpy(out+total,chunk,(size_t)got);total+=(size_t)got;
    }
    out[total]='\0';*out_size=total;rc=0;
youtube_api_done:
    memset(auth,0,sizeof(auth));
    if(request_id>=0)(void)sceHttpDeleteRequest(request_id);
    if(conn_id>=0)(void)sceHttpDeleteConnection(conn_id);
    if(template_id>=0)(void)sceHttpDeleteTemplate(template_id);
    return rc;
}

 
/* Download profile JPEGs only from Google's YouTube avatar image hosts. */
int32_t smarttube_avatar_http_get(const char *url,uint8_t *out,size_t out_cap,size_t *out_size)
{
    int32_t template_id=-1,conn_id=-1,request_id=-1,rc=-1,status=0;
    size_t total=0;
    char chunk[2048];
    int allowed=0;
    if(out_size)*out_size=0;
    if(!url||!out||out_cap<4||!out_size)return -1;
    if(strncmp(url,"https://yt3.ggpht.com/",22)==0||
       strncmp(url,"https://yt3.googleusercontent.com/",34)==0)allowed=1;
    if(!allowed||strchr(url,'\r')||strchr(url,'\n'))return -1;
    if(g_http_id<0){rc=ssl_stage_init();if(rc<0)return rc;rc=http_stage_init();if(rc<0)return rc;}
    template_id=sceHttpCreateTemplate(g_http_id,FEED_USER_AGENT,ORBIS_HTTP_VERSION_1_1,1);
    if(template_id<0){rc=template_id;goto avatar_done;}
    rc=sceHttpSetConnectTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);if(rc<0)goto avatar_done;
    rc=sceHttpSetRecvTimeOut(template_id,AVPLAYER_HTTP_TIMEOUT_US);if(rc<0)goto avatar_done;
    rc=sceHttpSetAutoRedirect(template_id,0);if(rc<0)goto avatar_done;
    conn_id=sceHttpCreateConnectionWithURL(template_id,url,0);
    if(conn_id<0){rc=conn_id;goto avatar_done;}
    request_id=sceHttpCreateRequestWithURL(conn_id,ORBIS_METHOD_GET,url,0);
    if(request_id<0){rc=request_id;goto avatar_done;}
    rc=sceHttpAddRequestHeader(request_id,"Accept","image/jpeg, image/png",0);if(rc<0)goto avatar_done;
    rc=sceHttpAddRequestHeader(request_id,"Accept-Encoding","identity",0);if(rc<0)goto avatar_done;
    rc=sceHttpSendRequest(request_id,NULL,0);if(rc<0)goto avatar_done;
    rc=sceHttpGetStatusCode(request_id,&status);if(rc<0)goto avatar_done;
    if(status!=200){rc=-status;goto avatar_done;}
    for(;;){
        int32_t got=sceHttpReadData(request_id,chunk,sizeof(chunk));
        if(got<0){rc=got;goto avatar_done;}
        if(got==0)break;
        if((size_t)got>out_cap-total){rc=-1;goto avatar_done;}
        memcpy(out+total,chunk,(size_t)got);total+=(size_t)got;
    }
    if(total<4||out[0]!=0xff||out[1]!=0xd8||out[total-2]!=0xff||out[total-1]!=0xd9){rc=-1;goto avatar_done;}
    *out_size=total;rc=0;
avatar_done:
    if(request_id>=0)(void)sceHttpDeleteRequest(request_id);
    if(conn_id>=0)(void)sceHttpDeleteConnection(conn_id);
    if(template_id>=0)(void)sceHttpDeleteTemplate(template_id);
    return rc;
}
