/*
 * SmartTubePS4 native UI and feed spike.
 *
 * Uses OpenOrbis VideoOut, Pad, Net, SSL and HTTP APIs. Feed parsing is
 * intentionally lightweight and bounded for a small native homebrew client.
 * Stream resolution displays a direct URL when the response provides one;
 * it does not decode signatureCipher URLs.
 */
#include <sys/types.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/AudioOut.h>
#include <orbis/Net.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

/* Real SceHttp/SceSsl ABI (OpenOrbis v0.5.1 headers declare these as
   `void f();`, hiding the ids and status codes we need). */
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
extern int32_t sceHttpCreateRequestWithURL(int32_t connId, int32_t method,
                                           const char *url,
                                           uint64_t contentLength);
extern int32_t sceHttpDeleteRequest(int32_t requestId);
extern int32_t sceHttpAddRequestHeader(int32_t requestId, const char *name,
                                       const char *value, uint32_t mode);
extern int32_t sceHttpSendRequest(int32_t requestId, const void *postData,
                                  size_t size);
extern int32_t sceHttpGetStatusCode(int32_t requestId, int32_t *statusCode);
extern int32_t sceHttpReadData(int32_t requestId, void *data, uint32_t size);
extern int32_t sceHttpsDisableOption(int32_t id, uint32_t flags);

#define SCREEN_W 1920
#define SCREEN_H 1080
#define BYTES_PER_PIXEL 4
#define FRAME_BUFFER_COUNT 3
#define FRAME_BUFFER_ALIGN 0x200000
#define FRAME_INTERVAL_US 16000
#define OPAQUE 0x80000000u

/* Method/version/flag values from master's _types/http.h; v0.5.1 has none. */
#define ORBIS_METHOD_GET 0
#define ORBIS_METHOD_POST 1
#define ORBIS_HTTP_VERSION_1_1 2
#define ORBIS_HTTPS_FLAG_SERVER_VERIFY 0x00000001u

#define NET_POOL_SIZE  (16 * 1024)
#define HTTP_POOL_SIZE (1024 * 1024)
#define SSL_POOL_SIZE  (1024 * 1024)
#define RESPONSE_CAPACITY (96 * 1024)
#define MAX_VIDEOS 24
#define TITLE_CAPACITY 96
#define URL_CAPACITY 2048
#define STATUS_CAPACITY 160
#define VISIBLE_ROWS 8

#define VIDEO_PIXEL_FORMAT 0x80000000u
#define VIDEO_TILING_LINEAR 1
#define VIDEO_ASPECT_RATIO_16_9 0

static uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return OPAQUE | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* A compact 5x7 uppercase/digit font: 0-9, A-Z, then : / . ? */
static const uint8_t font[40][5] = {
    {0x3e,0x51,0x49,0x45,0x3e}, {0x00,0x42,0x7f,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4b,0x31},
    {0x18,0x14,0x12,0x7f,0x10}, {0x27,0x45,0x45,0x45,0x39},
    {0x3e,0x49,0x49,0x49,0x32}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x26,0x49,0x49,0x49,0x3e},
    {0x7e,0x11,0x11,0x11,0x7e}, {0x7f,0x49,0x49,0x49,0x36},
    {0x3e,0x41,0x41,0x41,0x22}, {0x7f,0x41,0x41,0x22,0x1c},
    {0x7f,0x49,0x49,0x49,0x41}, {0x7f,0x09,0x09,0x09,0x01},
    {0x3e,0x41,0x49,0x49,0x7a}, {0x7f,0x08,0x08,0x08,0x7f},
    {0x00,0x41,0x7f,0x41,0x00}, {0x20,0x40,0x41,0x3f,0x01},
    {0x7f,0x08,0x14,0x22,0x41}, {0x7f,0x40,0x40,0x40,0x40},
    {0x7f,0x02,0x0c,0x02,0x7f}, {0x7f,0x04,0x08,0x10,0x7f},
    {0x3e,0x41,0x41,0x41,0x3e}, {0x7f,0x09,0x09,0x09,0x06},
    {0x3e,0x41,0x51,0x21,0x5e}, {0x7f,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7f,0x01,0x01},
    {0x3f,0x40,0x40,0x40,0x3f}, {0x1f,0x20,0x40,0x20,0x1f},
    {0x3f,0x40,0x38,0x40,0x3f}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43},
    {0x00,0x36,0x36,0x00,0x00}, {0x20,0x10,0x08,0x04,0x02},
    {0x00,0x60,0x60,0x00,0x00}, {0x02,0x01,0x51,0x09,0x06}
};

static void put_pixel(uint32_t *fb, int x, int y, uint32_t color) {
    if (x >= 0 && y >= 0 && x < SCREEN_W && y < SCREEN_H)
        fb[(size_t)y * SCREEN_W + x] = color;
}

static void fill(uint32_t *fb, int x, int y, int w, int h, uint32_t color) {
    int px, py;
    for (py = y; py < y + h; ++py)
        for (px = x; px < x + w; ++px)
            put_pixel(fb, px, py, color);
}

static void draw_text(uint32_t *fb, int x, int y, const char *text, int scale,
                      uint32_t color) {
    const unsigned char *s = (const unsigned char *)text;

    for (; *s; ++s, x += 6 * scale) {
        int idx = -1;
        int col, row;
        unsigned char c = *s;

        if (c >= '0' && c <= '9')
            idx = (int)(c - '0');
        else if (c >= 'A' && c <= 'Z')
            idx = 10 + (int)(c - 'A');
        else if (c >= 'a' && c <= 'z')
            idx = 10 + (int)(c - 'a');
        else if (c == ':')
            idx = 36;
        else if (c == '/')
            idx = 37;
        else if (c == '.')
            idx = 38;
        else if (c == '?')
            idx = 39;
        else if (c == '-')
            idx = -2;

        if (idx == -2) {
            fill(fb, x, y + 3 * scale, 4 * scale, scale, color);
            continue;
        }
        if (idx < 0)
            continue;

        for (col = 0; col < 5; ++col)
            for (row = 0; row < 7; ++row)
                if (font[idx][col] & (1u << row))
                    fill(fb, x + col * scale, y + row * scale,
                         scale, scale, color);
    }
}

/* ---------------------------------------------------------------- user --- */

static int32_t g_user_id = -1;

static void init_user(void) {
    OrbisUserServiceInitializeParams params;
    memset(&params, 0, sizeof(params));
    params.priority = 0x2BC;
    (void)sceUserServiceInitialize(&params);
    if (sceUserServiceGetInitialUser(&g_user_id) != 0 || g_user_id < 0)
        g_user_id = -1;
}

/* --------------------------------------------------------------- video --- */

static int32_t g_video_handle = -1;
static void *g_video_mem = NULL;
static off_t g_video_mem_offset = 0;
static size_t g_video_mem_size = 0;
static uint32_t *g_frames[FRAME_BUFFER_COUNT];
static int g_frame_index = 0;
static int64_t g_flip_arg = 0;

static void shutdown_video(void) {
    if (g_video_handle >= 0) {
        (void)sceVideoOutUnregisterBuffers(g_video_handle, 0);
        (void)sceVideoOutClose(g_video_handle);
        g_video_handle = -1;
    }
    if (g_video_mem != NULL) {
        (void)sceKernelMunmap(g_video_mem, g_video_mem_size);
        g_video_mem = NULL;
    }
    if (g_video_mem_size != 0) {
        (void)sceKernelReleaseDirectMemory(g_video_mem_offset, g_video_mem_size);
        g_video_mem_size = 0;
        g_video_mem_offset = 0;
    }
}

static int init_video(void) {
    const size_t frame_size = (size_t)SCREEN_W * SCREEN_H * BYTES_PER_PIXEL;
    OrbisVideoOutBufferAttribute attr;
    int32_t rc;
    size_t i;

    g_video_handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN,
                                     ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
    if (g_video_handle < 0)
        return -1;

    g_video_mem_size = ((frame_size * FRAME_BUFFER_COUNT + FRAME_BUFFER_ALIGN - 1) /
                        FRAME_BUFFER_ALIGN) * FRAME_BUFFER_ALIGN;

    rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(),
                                       g_video_mem_size, FRAME_BUFFER_ALIGN, 3,
                                       &g_video_mem_offset);
    if (rc < 0) {
        shutdown_video();
        return -1;
    }

    rc = sceKernelMapDirectMemory(&g_video_mem, g_video_mem_size, 0x33, 0,
                                  g_video_mem_offset, FRAME_BUFFER_ALIGN);
    if (rc < 0) {
        g_video_mem = NULL;
        shutdown_video();
        return -1;
    }

    memset(g_video_mem, 0, g_video_mem_size);
    for (i = 0; i < FRAME_BUFFER_COUNT; ++i)
        g_frames[i] = (uint32_t *)((uint8_t *)g_video_mem + frame_size * i);

    sceVideoOutSetBufferAttribute(&attr, VIDEO_PIXEL_FORMAT, VIDEO_TILING_LINEAR,
                                  VIDEO_ASPECT_RATIO_16_9, SCREEN_W, SCREEN_H,
                                  SCREEN_W);
    rc = sceVideoOutRegisterBuffers(g_video_handle, 0,
                                    (void *const *)g_frames,
                                    FRAME_BUFFER_COUNT, &attr);
    if (rc < 0) {
        shutdown_video();
        return -1;
    }
    return 0;
}

static void present_frame(void) {
    if (g_video_handle < 0)
        return;
    (void)sceVideoOutSubmitFlip(g_video_handle, g_frame_index,
                                ORBIS_VIDEO_OUT_FLIP_VSYNC, g_flip_arg++);
    g_frame_index = (g_frame_index + 1) % FRAME_BUFFER_COUNT;
}

/* ---------------------------------------------------------- controller --- */

static int g_pad_handle = -1;

static void init_controller(void) {
    if (g_user_id < 0 || scePadInit() != 0)
        return;
    g_pad_handle = scePadOpen(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
    if (g_pad_handle < 0)
        g_pad_handle = -1;
}

static uint32_t read_buttons(void) {
    OrbisPadData data;
    memset(&data, 0, sizeof(data));
    if (g_pad_handle < 0 || scePadReadState(g_pad_handle, &data) != 0)
        return 0;
    return data.buttons;
}

static void shutdown_controller(void) {
    if (g_pad_handle >= 0) {
        (void)scePadClose(g_pad_handle);
        g_pad_handle = -1;
    }
}

/* ------------------------------------------------------------- networking --- */

static int g_net_ready = 0;
static int g_ssl_id = -1;
static int g_http_id = -1;

static int init_http(void) {
    int32_t rc;

    /*
     * OpenOrbis toolchain releases differ in the declared return type of
     * sceNetInit, so call it without assigning or testing its return value.
     * sceNetPoolCreate is also left as a bare call: assigning it to an int
     * trips the toolchain's mismatched declaration.
     */
    sceNetInit();
    sceNetPoolCreate("SmartTubePS4", NET_POOL_SIZE, 0);
    g_net_ready = 1;

    rc = sceSslInit(SSL_POOL_SIZE);
    if (rc < 0) {
        sceNetTerm();
        g_net_ready = 0;
        return -1;
    }
    g_ssl_id = (int)rc;

    rc = sceHttpInit(0, g_ssl_id, HTTP_POOL_SIZE);
    if (rc < 0) {
        sceSslTerm();
        g_ssl_id = -1;
        sceNetTerm();
        g_net_ready = 0;
        return -1;
    }
    g_http_id = (int)rc;

    /*
     * Public hosts do not chain to the PS4 root-cert store, so peer
     * verification would fail every request.
     */
    (void)sceHttpsDisableOption(g_http_id, ORBIS_HTTPS_FLAG_SERVER_VERIFY);
    return 0;
}

static void shutdown_http(void) {
    if (g_http_id >= 0) {
        (void)sceHttpTerm(g_http_id);
        g_http_id = -1;
    }
    if (g_ssl_id >= 0) {
        sceSslTerm();
        g_ssl_id = -1;
    }
    if (g_net_ready) {
        sceNetTerm();
        g_net_ready = 0;
    }
}

/*
 * Bounded HTTPS request. Caller owns the response buffer. Returns HTTP status
 * code on success, -1 for transport/API errors, and -2 if the response is too
 * large for the supplied capacity.
 */
static int http_request(const char *url, const char *method, const char *body,
                       char *response, size_t capacity) {
    int32_t template_id = -1, connection_id = -1, request_id = -1;
    int32_t status_code = 0;
    int result = -1;
    size_t used = 0;
    const int is_post = (strcmp(method, "POST") == 0);

    if (g_http_id < 0 || capacity < 2)
        return -1;
    response[0] = '\0';

    template_id = sceHttpCreateTemplate(g_http_id,
                                        "Mozilla/5.0 (PlayStation 4; SmartTubePS4)",
                                        ORBIS_HTTP_VERSION_1_1, 1);
    if (template_id < 0)
        goto cleanup;

    connection_id = sceHttpCreateConnectionWithURL(template_id, url, 1);
    if (connection_id < 0)
        goto cleanup;

    request_id = sceHttpCreateRequestWithURL(
        connection_id, is_post ? ORBIS_METHOD_POST : ORBIS_METHOD_GET,
        url, is_post && body != NULL ? (uint64_t)strlen(body) : 0);
    if (request_id < 0)
        goto cleanup;

    (void)sceHttpAddRequestHeader(request_id, "Accept", "application/json", 0);
    if (is_post)
        (void)sceHttpAddRequestHeader(request_id, "Content-Type",
                                      "application/json; charset=utf-8", 0);

    if (sceHttpSendRequest(request_id, body,
                           is_post && body != NULL ? strlen(body) : 0) < 0)
        goto cleanup;
    if (sceHttpGetStatusCode(request_id, &status_code) < 0)
        goto cleanup;

    for (;;) {
        int32_t count;
        if (used + 1 >= capacity) {
            result = -2;
            goto cleanup;
        }
        count = sceHttpReadData(request_id, response + used,
                                (uint32_t)(capacity - used - 1));
        if (count < 0)
            goto cleanup;
        if (count == 0)
            break;
        used += (size_t)count;
    }
    response[used] = '\0';
    result = (int)status_code;

cleanup:
    if (request_id >= 0)
        (void)sceHttpDeleteRequest(request_id);
    if (connection_id >= 0)
        (void)sceHttpDeleteConnection(connection_id);
    if (template_id >= 0)
        (void)sceHttpDeleteTemplate(template_id);
    return result;
}

/* ---------------------------------------------------------- feed parsing --- */

typedef struct VideoItem {
    char id[32];
    char title[TITLE_CAPACITY];
} VideoItem;

static VideoItem g_videos[MAX_VIDEOS];
static int g_video_count = 0;
static int g_selected = 0;
static int g_scroll = 0;
static char g_status[STATUS_CAPACITY] = "STARTING";
static char g_stream_url[URL_CAPACITY] = "";
static int g_sponsor_count = 0;
static int g_resolved = 0;

static const char *g_searches[] = {
    "TRENDING", "MUSIC", "GAMING", "SCIENCE", "NEWS"
};
static int g_search_index = 0;

static void json_copy_string(const char *src, char *dst, size_t cap) {
    size_t out = 0;
    const char *p = src;

    if (cap == 0)
        return;
    dst[0] = '\0';
    while (*p && *p != '"' && out + 1 < cap) {
        if (*p == '\\' && p[1]) {
            ++p;
            if (*p == 'n' || *p == 'r' || *p == 't')
                dst[out++] = ' ';
            else
                dst[out++] = *p;
            ++p;
        } else {
            dst[out++] = *p++;
        }
    }
    dst[out] = '\0';
}

static const char *find_json_string(const char *start, const char *key) {
    const char *p = strstr(start, key);
    if (p == NULL)
        return NULL;
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == ':')
        ++p;
    if (*p != '"')
        return NULL;
    return p + 1;
}

static int add_video(const char *id, const char *title) {
    VideoItem *item;

    if (id == NULL || *id == '\0' || g_video_count >= MAX_VIDEOS)
        return 0;
    if (strlen(id) >= sizeof(g_videos[0].id))
        return 0;

    item = &g_videos[g_video_count++];
    snprintf(item->id, sizeof(item->id), "%s", id);
    if (title == NULL || *title == '\0')
        snprintf(item->title, sizeof(item->title), "YOUTUBE VIDEO");
    else
        snprintf(item->title, sizeof(item->title), "%s", title);
    return 1;
}

/* Parse InnerTube's repeated videoId and nearby text title fields. */
static int parse_innertube_feed(const char *json) {
    const char *p = json;
    int before = g_video_count;

    while ((p = strstr(p, "\"videoId\"")) != NULL &&
           g_video_count < MAX_VIDEOS) {
        char id[32];
        char title[TITLE_CAPACITY];
        const char *id_value = find_json_string(p, "\"videoId\"");
        const char *object_end;
        const char *title_key;
        int title_found = 0;

        if (id_value == NULL) {
            p += 9;
            continue;
        }
        json_copy_string(id_value, id, sizeof(id));
        object_end = strchr(id_value, '}');
        if (object_end == NULL)
            object_end = id_value + strlen(id_value);

        title[0] = '\0';
        title_key = strstr(id_value, "\"text\"");
        if (title_key != NULL && title_key < object_end) {
            const char *text_value = find_json_string(title_key, "\"text\"");
            if (text_value != NULL && text_value < object_end) {
                json_copy_string(text_value, title, sizeof(title));
                title_found = title[0] != '\0';
            }
        }
        if (add_video(id, title_found ? title : "YOUTUBE VIDEO"))
            ++before;
        p = id_value + strlen(id_value);
    }
    return g_video_count;
}

/* Piped-compatible /api/v1/trending response fallback. */
static int parse_piped_feed(const char *json) {
    const char *p = json;
    int initial = g_video_count;

    while ((p = strstr(p, "\"url\"")) != NULL &&
           g_video_count < MAX_VIDEOS) {
        char path[128];
        char title[TITLE_CAPACITY];
        const char *url_value = find_json_string(p, "\"url\"");
        const char *title_key;
        const char *id = NULL;

        if (url_value == NULL) {
            p += 5;
            continue;
        }
        json_copy_string(url_value, path, sizeof(path));
        if (strncmp(path, "/watch?v=", 9) == 0)
            id = path + 9;
        else if (strncmp(path, "https://www.youtube.com/watch?v=", 32) == 0)
            id = path + 32;
        else if (strncmp(path, "https://youtube.com/watch?v=", 28) == 0)
            id = path + 28;

        if (id != NULL) {
            char id_only[32];
            size_t n = 0;
            while (id[n] && id[n] != '&' && n + 1 < sizeof(id_only)) {
                id_only[n] = id[n];
                ++n;
            }
            id_only[n] = '\0';

            title[0] = '\0';
            title_key = strstr(url_value, "\"title\"");
            if (title_key != NULL) {
                const char *title_value = find_json_string(title_key, "\"title\"");
                if (title_value != NULL)
                    json_copy_string(title_value, title, sizeof(title));
            }
            (void)add_video(id_only, title);
        }
        p = url_value + strlen(url_value);
    }
    return g_video_count - initial;
}

static int fetch_feed(void) {
    static char response[RESPONSE_CAPACITY];
    char request_body[768];
    char fallback_url[320];
    const char *endpoint;
    const int trending = (g_search_index == 0);
    const char *query = trending ? NULL : g_searches[g_search_index];
    int status;

    g_video_count = 0;
    g_selected = 0;
    g_scroll = 0;
    g_resolved = 0;

    if (trending) {
        endpoint = "https://youtube.com/youtubei/v1/browse";
        snprintf(request_body, sizeof(request_body),
            "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\","
            "\"clientVersion\":\"1.60.19\",\"hl\":\"en\",\"gl\":\"US\"}},"
            "\"browseId\":\"FEtrending\"}");
    } else {
        endpoint = "https://youtube.com/youtubei/v1/search";
        snprintf(request_body, sizeof(request_body),
            "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\","
            "\"clientVersion\":\"1.60.19\",\"hl\":\"en\",\"gl\":\"US\"}},"
            "\"query\":\"%s\"}", query);
    }

    snprintf(g_status, sizeof(g_status), "LOADING YOUTUBE");
    status = http_request(endpoint, "POST", request_body, response,
                          sizeof(response));
    if (status >= 200 && status < 300) {
        (void)parse_innertube_feed(response);
        if (g_video_count > 0) {
            snprintf(g_status, sizeof(g_status), "YOUTUBE FEED READY");
            return 0;
        }
    }

    if (trending)
        snprintf(fallback_url, sizeof(fallback_url),
                 "https://private.coffee/api/v1/trending?region=US");
    else
        snprintf(fallback_url, sizeof(fallback_url),
                 "https://private.coffee/api/v1/search?q=%s&filter=videos",
                 query);

    snprintf(g_status, sizeof(g_status), "TRYING PRIVATE COFFEE");
    status = http_request(fallback_url, "GET", NULL, response,
                          sizeof(response));
    if (status >= 200 && status < 300 &&
        parse_piped_feed(response) > 0) {
        snprintf(g_status, sizeof(g_status), "PIPED FALLBACK READY");
        return 0;
    }

    snprintf(g_status, sizeof(g_status), "FEED UNAVAILABLE");
    return -1;
}

/* -------------------------------------------------------- stream / SponsorBlock --- */

static void resolve_selected_video(void) {
    static char response[RESPONSE_CAPACITY];
    char url[256];
    char player_body[768];
    char sponsor_url[512];
    const char *p;
    int status;

    if (g_selected < 0 || g_selected >= g_video_count) {
        snprintf(g_status, sizeof(g_status), "NO VIDEO SELECTED");
        g_resolved = 0;
        return;
    }

    snprintf(g_status, sizeof(g_status), "RESOLVING VIDEO");
    snprintf(player_body, sizeof(player_body),
        "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\","
        "\"clientVersion\":\"1.60.19\",\"hl\":\"en\",\"gl\":\"US\"}},"
        "\"videoId\":\"%s\"}", g_videos[g_selected].id);

    status = http_request("https://youtube.com/youtubei/v1/player",
                          "POST", player_body, response, sizeof(response));
    g_stream_url[0] = '\0';

    if (status >= 200 && status < 300) {
        p = find_json_string(response, "\"url\"");
        if (p != NULL)
            json_copy_string(p, g_stream_url, sizeof(g_stream_url));

        if (g_stream_url[0] == '\0') {
            p = find_json_string(response, "\"hlsManifestUrl\"");
            if (p != NULL)
                json_copy_string(p, g_stream_url, sizeof(g_stream_url));
        }
    }

    /*
     * Fallback to Piped stream metadata if InnerTube did not return a direct
     * URL. Piped's stream endpoint typically returns audio/video URL fields;
     * this lightweight parser looks for the first direct "url" string.
     */
    if (g_stream_url[0] == '\0') {
        snprintf(url, sizeof(url),
                 "https://private.coffee/api/v1/streams/%s",
                 g_videos[g_selected].id);
        status = http_request(url, "GET", NULL, response, sizeof(response));
        if (status >= 200 && status < 300) {
            p = find_json_string(response, "\"url\"");
            if (p != NULL)
                json_copy_string(p, g_stream_url, sizeof(g_stream_url));
        }
    }

    g_sponsor_count = 0;
    snprintf(sponsor_url, sizeof(sponsor_url),
        "https://sponsor.ajay.app/api/skipSegments?videoID=%s"
        "&categories=%%5B%%22sponsor%%22,%%22selfpromo%%22,"
        "%%22intro%%22,%%22outro%%22,%%22interaction%%22%%5D",
        g_videos[g_selected].id);
    status = http_request(sponsor_url, "GET", NULL, response, sizeof(response));

    /* A 404 is normal: it means the video has no submitted segments. */
    if (status >= 200 && status < 300) {
        p = response;
        while ((p = strstr(p, "\"segment\"")) != NULL) {
            ++g_sponsor_count;
            p += 9;
        }
    }

    if (g_stream_url[0] != '\0')
        snprintf(g_status, sizeof(g_status), "STREAM FOUND - SPONSOR SEGMENTS %d",
                 g_sponsor_count);
    else
        snprintf(g_status, sizeof(g_status), "NO DIRECT STREAM URL - SEGMENTS %d",
                 g_sponsor_count);
    g_resolved = 1;
}

/* ------------------------------------------------------------- rendering --- */

static void render_screen(void) {
    uint32_t *fb = g_frames[g_frame_index];
    int row;
    int first;

    if (fb == NULL)
        return;

    fill(fb, 0, 0, SCREEN_W, SCREEN_H, rgb(10, 12, 18));
    fill(fb, 64, 54, 1792, 5, rgb(240, 40, 64));

    draw_text(fb, 84, 92, "SMARTTUBE PS4", 7, rgb(248, 249, 252));
    draw_text(fb, 86, 164, g_searches[g_search_index], 3, rgb(255, 75, 92));

    fill(fb, 80, 235, 1760, 66, rgb(28, 32, 42));
    fill(fb, 80, 235, 8, 66, rgb(240, 40, 64));
    draw_text(fb, 112, 256, g_status, 3, rgb(220, 226, 238));

    fill(fb, 80, 335, 1760, 610, rgb(19, 22, 30));
    draw_text(fb, 112, 362, "VIDEOS", 3, rgb(130, 145, 170));

    first = g_scroll;
    for (row = 0; row < VISIBLE_ROWS; ++row) {
        int index = first + row;
        int y = 410 + row * 62;
        if (index >= g_video_count)
            break;

        if (index == g_selected) {
            fill(fb, 104, y - 10, 1710, 50, rgb(48, 34, 42));
            fill(fb, 104, y - 10, 7, 50, rgb(255, 54, 77));
        } else {
            fill(fb, 104, y + 38, 1710, 1, rgb(38, 42, 52));
        }

        draw_text(fb, 128, y, g_videos[index].title, 2,
                  index == g_selected ? rgb(255, 255, 255) :
                                        rgb(196, 203, 216));
    }

    if (g_video_count == 0)
        draw_text(fb, 128, 432, "NO VIDEOS - TRIANGLE TO RETRY SEARCH",
                  2, rgb(190, 198, 210));

    fill(fb, 80, 970, 1760, 55, rgb(22, 26, 35));
    draw_text(fb, 104, 988, "UP DOWN SCROLL", 2, rgb(150, 164, 188));
    draw_text(fb, 560, 988, "TRIANGLE SEARCH", 2, rgb(150, 164, 188));
    draw_text(fb, 1040, 988, "CROSS RESOLVE", 2, rgb(255, 83, 101));
    draw_text(fb, 1480, 988, "OPTIONS EXIT", 2, rgb(150, 164, 188));

    if (g_resolved) {
        char line[128];
        size_t i;

        fill(fb, 80, 1018, 1760, 54, rgb(28, 32, 42));
        if (g_stream_url[0] != '\0') {
            /* Panel width fits ~120 characters at scale 2. */
            for (i = 0; i < 120 && g_stream_url[i] != '\0'; ++i)
                line[i] = g_stream_url[i];
            line[i] = '\0';
            draw_text(fb, 100, 1026, line, 2, rgb(160, 224, 180));
        } else {
            draw_text(fb, 100, 1026, "NO STREAM URL RESOLVED", 2,
                      rgb(255, 176, 96));
        }
        snprintf(line, sizeof(line), "SPONSOR SEGMENTS %d", g_sponsor_count);
        draw_text(fb, 100, 1050, line, 2, rgb(150, 164, 188));
    }
}

/* ---------------------------------------------------------------- main --- */

int main(int argc, char **argv) {
    int running = 1;
    uint32_t previous_buttons = 0;

    (void)argc;
    (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);

    init_user();
    if (init_video() != 0) {
        shutdown_video();
        return 1;
    }

    init_controller();
    if (init_http() == 0)
        (void)fetch_feed();
    else
        snprintf(g_status, sizeof(g_status), "HTTPS INITIALIZATION FAILED");

    while (running) {
        uint32_t buttons = read_buttons();
        uint32_t pressed = buttons & ~previous_buttons;

        if (pressed & ORBIS_PAD_BUTTON_OPTIONS)
            running = 0;

        if (pressed & ORBIS_PAD_BUTTON_UP) {
            if (g_selected > 0)
                --g_selected;
            if (g_selected < g_scroll)
                g_scroll = g_selected;
        }
        if (pressed & ORBIS_PAD_BUTTON_DOWN) {
            if (g_selected + 1 < g_video_count)
                ++g_selected;
            if (g_selected >= g_scroll + VISIBLE_ROWS)
                g_scroll = g_selected - VISIBLE_ROWS + 1;
        }

        if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
            g_search_index = (g_search_index + 1) %
                             (int)(sizeof(g_searches) / sizeof(g_searches[0]));
            g_stream_url[0] = '\0';
            if (g_http_id >= 0)
                (void)fetch_feed();
        }

        if (pressed & ORBIS_PAD_BUTTON_CROSS) {
            if (g_http_id >= 0)
                resolve_selected_video();
            else
                snprintf(g_status, sizeof(g_status), "HTTPS UNAVAILABLE");
        }

        render_screen();
        present_frame();
        previous_buttons = buttons;
        sceKernelUsleep(FRAME_INTERVAL_US);
    }

    shutdown_http();
    shutdown_controller();
    shutdown_video();
    return 0;
}
