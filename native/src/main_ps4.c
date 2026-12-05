/* SmartTube PS4 native feed milestone: OpenOrbis framebuffer, pad and HTTPS. */
#include <sys/types.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <orbis/AudioOut.h>
#include <orbis/Http.h>
#include <orbis/Net.h>
#include <orbis/Pad.h>
#include <orbis/Ssl.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

#define SCREEN_W 1920
#define SCREEN_H 1080
#define FRAME_BUFFER_COUNT 3
#define FRAME_BUFFER_ALIGN 0x200000
#define FRAME_INTERVAL_US 16000
#define HTTP_POOL_SIZE (256 * 1024)
#define SSL_POOL_SIZE (128 * 1024)
#define RESPONSE_CAP (128 * 1024)
#define VIDEO_COUNT 8
#define OPAQUE 0x80000000u
#define VIDEO_PIXEL_FORMAT 0x80000000u
#define VIDEO_TILING_LINEAR 1
#define VIDEO_ASPECT_RATIO_16_9 0

static uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) {
    return OPAQUE | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static int32_t g_user_id = -1;
static int32_t g_video_handle = -1;
static void *g_video_mem;
static off_t g_video_mem_offset;
static size_t g_video_mem_size;
static uint32_t *g_frames[FRAME_BUFFER_COUNT];
static int g_frame_index;
static int64_t g_flip_arg;
static int g_pad_handle = -1;
static int g_pad_ready;
static int g_net_ready;
static int32_t g_ssl_id = -1;
static int32_t g_http_id = -1;
static int32_t g_audio_port = -1;

static int init_user(void) {
    OrbisUserServiceInitializeParams p;
    int32_t rc;
    memset(&p, 0, sizeof(p));
    p.priority = 0x2BC;
    rc = sceUserServiceInitialize(&p);
    if (rc != 0 && rc != (int32_t)0x80960002u)
        fprintf(stderr, "sceUserServiceInitialize: 0x%08x\n", (uint32_t)rc);
    rc = sceUserServiceGetInitialUser(&g_user_id);
    if (rc != 0 || g_user_id < 0) { g_user_id = -1; return -1; }
    return 0;
}

static void shutdown_video(void) {
    if (g_video_handle >= 0) {
        sceVideoOutUnregisterBuffers(g_video_handle, 0);
        sceVideoOutClose(g_video_handle);
        g_video_handle = -1;
    }
    if (g_video_mem) { sceKernelMunmap(g_video_mem, g_video_mem_size); g_video_mem = NULL; }
    if (g_video_mem_size) {
        sceKernelReleaseDirectMemory(g_video_mem_offset, g_video_mem_size);
        g_video_mem_size = 0;
    }
}

static int init_video(void) {
    size_t i, frame_size = (size_t)SCREEN_W * SCREEN_H * 4;
    OrbisVideoOutBufferAttribute attr;
    int32_t rc;
    g_video_handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
    if (g_video_handle < 0) return -1;
    g_video_mem_size = ((frame_size * FRAME_BUFFER_COUNT + FRAME_BUFFER_ALIGN - 1) /
                        FRAME_BUFFER_ALIGN) * FRAME_BUFFER_ALIGN;
    rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), g_video_mem_size,
                                       FRAME_BUFFER_ALIGN, 3, &g_video_mem_offset);
    if (rc < 0) { shutdown_video(); return -1; }
    rc = sceKernelMapDirectMemory(&g_video_mem, g_video_mem_size, 0x33, 0,
                                  g_video_mem_offset, FRAME_BUFFER_ALIGN);
    if (rc < 0) { g_video_mem = NULL; shutdown_video(); return -1; }
    memset(g_video_mem, 0, g_video_mem_size);
    for (i = 0; i < FRAME_BUFFER_COUNT; ++i)
        g_frames[i] = (uint32_t *)((uint8_t *)g_video_mem + frame_size * i);
    sceVideoOutSetBufferAttribute(&attr, VIDEO_PIXEL_FORMAT, VIDEO_TILING_LINEAR,
                                  VIDEO_ASPECT_RATIO_16_9, SCREEN_W, SCREEN_H, SCREEN_W);
    rc = sceVideoOutRegisterBuffers(g_video_handle, 0, (void *const *)g_frames,
                                    FRAME_BUFFER_COUNT, &attr);
    if (rc < 0) { shutdown_video(); return -1; }
    return 0;
}

static void present_frame(void) {
    if (g_video_handle >= 0) {
        sceVideoOutSubmitFlip(g_video_handle, g_frame_index, ORBIS_VIDEO_OUT_FLIP_VSYNC, g_flip_arg++);
        g_frame_index = (g_frame_index + 1) % FRAME_BUFFER_COUNT;
    }
}

static int init_controller(void) {
    int32_t rc;
    if (g_user_id < 0) return -1;
    rc = scePadInit();
    if (rc != 0) return -1;
    g_pad_handle = scePadOpen(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
    if (g_pad_handle < 0) { g_pad_handle = -1; return -1; }
    g_pad_ready = 1;
    return 0;
}

static uint32_t read_buttons(void) {
    OrbisPadData data;
    memset(&data, 0, sizeof(data));
    if (!g_pad_ready || g_pad_handle < 0 || scePadReadState(g_pad_handle, &data) != 0) return 0;
    return data.buttons;
}

static void shutdown_controller(void) {
    if (g_pad_handle >= 0) { scePadClose(g_pad_handle); g_pad_handle = -1; }
    g_pad_ready = 0;
}

static void init_audio(void) {
    (void)sceAudioOutInit();
    g_audio_port = sceAudioOutOpen(g_user_id >= 0 ? g_user_id : ORBIS_USER_SERVICE_USER_ID_SYSTEM,
        ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, 512, 48000, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
}

static void shutdown_audio(void) {
    if (g_audio_port >= 0) { sceAudioOutClose(g_audio_port); g_audio_port = -1; }
}

/* Networking init follows the v0.5.1-compatible initialization already used by the app. */
static int init_net(void) {
    sceNetInit();
    g_net_ready = 1;
    g_ssl_id = sceSslInit(SSL_POOL_SIZE);
    if (g_ssl_id < 0) return -1;
    g_http_id = sceHttpInit(0, g_ssl_id, HTTP_POOL_SIZE);
    if (g_http_id < 0) return -1;
    return 0;
}

static void shutdown_net(void) {
    if (g_http_id >= 0) { sceHttpTerm(g_http_id); g_http_id = -1; }
    if (g_ssl_id >= 0) { sceSslTerm(); g_ssl_id = -1; }
    if (g_net_ready) { sceNetTerm(); g_net_ready = 0; }
}

/* OpenOrbis Http exposes verification through this callback. Returning success
 * accepts the peer certificate; use only for public read-only API endpoints. */
static int32_t accept_tls_certificate(int32_t ssl_ctx, uint32_t verify_error,
                                      void * const certs[], int32_t cert_count, void *arg) {
    (void)ssl_ctx; (void)verify_error; (void)certs; (void)cert_count; (void)arg;
    return 0;
}

static int https_request(const char *method, const char *url, const char *body,
                         char *response, size_t capacity, int32_t *http_status) {
    int32_t tpl = -1, conn = -1, req = -1, rc, status = 0;
    size_t used = 0;
    int is_post = (strcmp(method, "POST") == 0);
    if (g_http_id < 0 || !url || !response || capacity < 2) return -1;
    response[0] = '\0';
    tpl = sceHttpCreateTemplate(g_http_id, "SmartTubePS4/1.0", ORBIS_HTTP_VERSION_1_1, 1);
    if (tpl < 0) goto done;
    (void)sceHttpsSetSslCallback(tpl, accept_tls_certificate, NULL);
    conn = sceHttpCreateConnectionWithURL(tpl, url, 1);
    if (conn < 0) goto done;
    req = sceHttpCreateRequestWithURL(conn, is_post ? ORBIS_METHOD_POST : ORBIS_METHOD_GET,
                                      url, is_post ? strlen(body ? body : "") : 0);
    if (req < 0) goto done;
    if (is_post) {
        (void)sceHttpAddRequestHeader(req, "Content-Type", "application/json", 0);
        (void)sceHttpAddRequestHeader(req, "Accept", "application/json", 0);
    }
    rc = sceHttpSendRequest(req, is_post ? body : NULL, is_post ? strlen(body ? body : "") : 0);
    if (rc < 0 || sceHttpGetStatusCode(req, &status) < 0) goto done;
    if (http_status) *http_status = status;
    while (used + 1 < capacity) {
        rc = sceHttpReadData(req, response + used, (uint32_t)(capacity - used - 1));
        if (rc <= 0) break;
        used += (size_t)rc;
    }
    response[used] = '\0';
    rc = (status >= 200 && status < 300) ? 0 : -1;
    goto finish;
done:
    rc = -1;
finish:
    if (req >= 0) sceHttpDeleteRequest(req);
    if (conn >= 0) sceHttpDeleteConnection(conn);
    if (tpl >= 0) sceHttpDeleteTemplate(tpl);
    return rc;
}

static const char *const queries[] = { "gaming", "music", "tech" };
static int g_query_index;
static int g_selected;
static int g_video_total;
static char g_feed_json[RESPONSE_CAP];
static char g_status[256] = "CONNECTING TO YOUTUBE";
static char g_detail[384] = "CROSS SELECTS  TRIANGLE CHANGES SEARCH";

typedef struct VideoItem {
    char id[48];
    char title[112];
    char channel[80];
    char duration[24];
} VideoItem;
static VideoItem g_videos[VIDEO_COUNT];

static const char *find_after(const char *from, const char *key) {
    const char *p = strstr(from, key);
    return p ? p + strlen(key) : NULL;
}

/* Reads a JSON string after a known marker, unescaping common JSON escapes. */
static int json_string(const char *from, const char *marker, char *out, size_t cap) {
    const char *p = find_after(from, marker);
    size_t n = 0;
    if (!p || cap == 0) return 0;
    while (*p && *p != '"' && n + 1 < cap) {
        if (*p == '\\' && p[1]) {
            ++p;
            if (*p == 'n' || *p == 'r' || *p == 't') out[n++] = ' ';
            else out[n++] = *p;
        } else if ((unsigned char)*p >= 32) out[n++] = *p;
        ++p;
    }
    out[n] = '\0';
    return n > 0;
}

static void safe_text(char *s) {
    size_t i;
    for (i = 0; s[i]; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'a' && c <= 'z') s[i] = (char)(c - 'a' + 'A');
        else if (!(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != ' ' && c != ':' && c != '-' && c != '.' && c != '/' && c != '_' && c != '?') s[i] = ' ';
    }
}

/* InnerTube browse/search objects and Piped lists both contain videoId/url and title. */
static int parse_feed(const char *json, int piped) {
    const char *p = json;
    int count = 0;
    memset(g_videos, 0, sizeof(g_videos));
    while (count < VIDEO_COUNT && (p = strstr(p, piped ? "\"title\":" : "\"videoId\":")) != NULL) {
        const char *start = p;
        char id[48] = "", title[112] = "", channel[80] = "", duration[24] = "";
        if (piped) {
            (void)json_string(start, "\"url\":\"", id, sizeof(id));
            if (!id[0]) (void)json_string(start, "\"videoId\":\"", id, sizeof(id));
            (void)json_string(start, "\"title\":\"", title, sizeof(title));
            (void)json_string(start, "\"uploader\":\"", channel, sizeof(channel));
        } else {
            (void)json_string(start, "\"videoId\":\"", id, sizeof(id));
            (void)json_string(start, "\"title\":{\"runs\":[{\"text\":\"", title, sizeof(title));
            if (!title[0]) (void)json_string(start, "\"title\":{\"simpleText\":\"", title, sizeof(title));
            (void)json_string(start, "\"ownerText\":{\"runs\":[{\"text\":\"", channel, sizeof(channel));
            if (!channel[0]) (void)json_string(start, "\"shortBylineText\":{\"runs\":[{\"text\":\"", channel, sizeof(channel));
        }
        (void)json_string(start, "\"lengthText\":{\"simpleText\":\"", duration, sizeof(duration));
        if (!duration[0]) (void)json_string(start, "\"duration\":", duration, sizeof(duration));
        if (id[0] && title[0]) {
            strncpy(g_videos[count].id, id, sizeof(g_videos[count].id) - 1);
            strncpy(g_videos[count].title, title, sizeof(g_videos[count].title) - 1);
            strncpy(g_videos[count].channel, channel[0] ? channel : "YOUTUBE", sizeof(g_videos[count].channel) - 1);
            strncpy(g_videos[count].duration, duration[0] ? duration : "--:--", sizeof(g_videos[count].duration) - 1);
            safe_text(g_videos[count].title);
            safe_text(g_videos[count].channel);
            safe_text(g_videos[count].duration);
            ++count;
        }
        p = start + 8;
    }
    g_video_total = count;
    if (g_selected >= count) g_selected = count ? count - 1 : 0;
    return count;
}

static int load_feed(void) {
    char url[512], body[1024];
    int32_t status = 0;
    int rc;
    g_video_total = 0;
    (void)snprintf(body, sizeof(body),
        "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.59.0\",\"hl\":\"en\",\"gl\":\"US\"}},\"browseId\":\"FEtrending\"}");
    if (g_query_index != 0) {
        (void)snprintf(body, sizeof(body),
            "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.59.0\",\"hl\":\"en\",\"gl\":\"US\"}},\"query\":\"%s\"}", queries[g_query_index]);
        (void)snprintf(url, sizeof(url), "https://youtube.com/youtubei/v1/search?prettyPrint=false");
    } else {
        (void)snprintf(url, sizeof(url), "https://youtube.com/youtubei/v1/browse?prettyPrint=false");
    }
    (void)snprintf(g_status, sizeof(g_status), "LOADING %s FROM YOUTUBE", queries[g_query_index]);
    rc = https_request("POST", url, body, g_feed_json, sizeof(g_feed_json), &status);
    if (rc == 0 && parse_feed(g_feed_json, 0) > 0) {
        (void)snprintf(g_status, sizeof(g_status), "YOUTUBE ANDROID VR  HTTP %ld", (long)status);
        return 0;
    }
    /* Piped-compatible public instance fallback; private.coffee exposes this API. */
    (void)snprintf(url, sizeof(url), "https://private.coffee/api/v1/trending?region=US");
    rc = https_request("GET", url, NULL, g_feed_json, sizeof(g_feed_json), &status);
    if (rc == 0 && parse_feed(g_feed_json, 1) > 0) {
        (void)snprintf(g_status, sizeof(g_status), "PRIVATE COFFEE FALLBACK  HTTP %ld", (long)status);
        return 0;
    }
    (void)snprintf(g_status, sizeof(g_status), "FEED UNAVAILABLE  CHECK NETWORK");
    return -1;
}

static void fetch_selected_details(void) {
    char url[512], body[1024], player_json[RESPONSE_CAP], sponsor_json[8192];
    char stream_url[256] = "STREAM URL NOT FOUND", segments[160] = "SPONSORBLOCK UNAVAILABLE";
    int32_t status = 0;
    const char *p;
    VideoItem *v;
    if (g_video_total <= 0) { (void)snprintf(g_detail, sizeof(g_detail), "NO VIDEO SELECTED"); return; }
    v = &g_videos[g_selected];
    (void)snprintf(body, sizeof(body),
        "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.59.0\",\"hl\":\"en\",\"gl\":\"US\"}},\"videoId\":\"%s\"}", v->id);
    (void)snprintf(url, sizeof(url), "https://youtube.com/youtubei/v1/player?prettyPrint=false");
    if (https_request("POST", url, body, player_json, sizeof(player_json), &status) == 0) {
        p = strstr(player_json, "\"url\":\"");
        if (p) (void)json_string(p, "\"url\":\"", stream_url, sizeof(stream_url));
        if (!p) {
            p = strstr(player_json, "\"hlsManifestUrl\":\"");
            if (p) (void)json_string(p, "\"hlsManifestUrl\":\"", stream_url, sizeof(stream_url));
        }
        if (stream_url[0]) safe_text(stream_url);
    }
    /* SponsorBlock's public API returns [] for videos without submitted segments. */
    (void)snprintf(url, sizeof(url),
        "https://sponsor.ajay.app/api/skipSegments/%s?categories=%%5B%%22sponsor%%22,%%22selfpromo%%22,%%22intro%%22,%%22outro%%22,%%22interaction%%22%%5D", v->id);
    if (https_request("GET", url, NULL, sponsor_json, sizeof(sponsor_json), &status) == 0) {
        if (strcmp(sponsor_json, "[]") == 0 || !strstr(sponsor_json, "category"))
            (void)snprintf(segments, sizeof(segments), "SPONSORBLOCK: NO SEGMENTS");
        else
            (void)snprintf(segments, sizeof(segments), "SPONSORBLOCK SEGMENTS FOUND");
    } else if (status == 404) {
        (void)snprintf(segments, sizeof(segments), "SPONSORBLOCK: NO SEGMENTS");
    } else {
        (void)snprintf(segments, sizeof(segments), "SPONSORBLOCK REQUEST FAILED");
    }
    (void)snprintf(g_detail, sizeof(g_detail), "STREAM %.215s  %s", stream_url, segments);
}

/* 5x7 uppercase/digit font. Punctuation is intentionally minimal for readable TV text. */
static const uint8_t glyphs[36][5] = {
 {0x3e,0x51,0x49,0x45,0x3e},{0x00,0x42,0x7f,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4b,0x31},{0x18,0x14,0x12,0x7f,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3c,0x4a,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},{0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1e},
 {0x7e,0x11,0x11,0x11,0x7e},{0x7f,0x49,0x49,0x49,0x36},{0x3e,0x41,0x41,0x41,0x22},{0x7f,0x41,0x41,0x22,0x1c},{0x7f,0x49,0x49,0x49,0x41},{0x7f,0x09,0x09,0x09,0x01},{0x3e,0x41,0x49,0x49,0x7a},{0x7f,0x08,0x08,0x08,0x7f},{0x00,0x41,0x7f,0x41,0x00},{0x20,0x40,0x41,0x3f,0x01},
 {0x7f,0x08,0x14,0x22,0x41},{0x7f,0x40,0x40,0x40,0x40},{0x7f,0x02,0x0c,0x02,0x7f},{0x7f,0x04,0x08,0x10,0x7f},{0x3e,0x41,0x41,0x41,0x3e},{0x7f,0x09,0x09,0x09,0x06},{0x3e,0x41,0x51,0x21,0x5e},{0x7f,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{0x01,0x01,0x7f,0x01,0x01},
 {0x3f,0x40,0x40,0x40,0x3f},{0x1f,0x20,0x40,0x20,0x1f},{0x3f,0x40,0x38,0x40,0x3f},{0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43}
};

static void put_pixel(uint32_t *fb, int x, int y, uint32_t c) {
    if (x >= 0 && y >= 0 && x < SCREEN_W && y < SCREEN_H) fb[y * SCREEN_W + x] = c;
}
static void fill(uint32_t *fb, int x, int y, int w, int h, uint32_t c) {
    int xx, yy;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCREEN_W) w = SCREEN_W - x;
    if (y + h > SCREEN_H) h = SCREEN_H - y;
    for (yy = y; yy < y + h; ++yy)
        for (xx = x; xx < x + w; ++xx) fb[yy * SCREEN_W + xx] = c;
}
static void draw_text(uint32_t *fb, int x, int y, const char *s, int scale, uint32_t c) {
    for (; *s && x < SCREEN_W - 6 * scale; ++s, x += 6 * scale) {
        int idx = -1, col, row;
        unsigned char ch = (unsigned char)*s;
        if (ch >= '0' && ch <= '9') idx = ch - '0';
        else if (ch >= 'A' && ch <= 'Z') idx = 10 + ch - 'A';
        if (idx >= 0) {
            for (col = 0; col < 5; ++col)
                for (row = 0; row < 7; ++row)
                    if (glyphs[idx][col] & (1u << row)) fill(fb, x + col * scale, y + row * scale, scale, scale, c);
        } else if (ch == '-' || ch == '_') fill(fb, x, y + 3 * scale, 4 * scale, scale, c);
        else if (ch == ':') { fill(fb, x + scale, y + scale, scale, scale, c); fill(fb, x + scale, y + 5 * scale, scale, scale, c); }
        else if (ch == '.') fill(fb, x + scale, y + 6 * scale, scale, scale, c);
        else if (ch == '/') { int k; for (k = 0; k < 5; ++k) fill(fb, x + (4-k)*scale, y + k*scale, scale, scale, c); }
    }
}

static void render_screen(void) {
    uint32_t *fb = g_frames[g_frame_index];
    int i, row_y = 292;
    if (!fb) return;
    fill(fb, 0, 0, SCREEN_W, SCREEN_H, rgb(10, 12, 19));
    fill(fb, 72, 64, 1776, 8, rgb(234, 48, 65));
    draw_text(fb, 100, 105, "SMARTTUBE PS4", 7, rgb(250, 250, 252));
    draw_text(fb, 102, 175, g_query_index == 0 ? "TRENDING NOW" : queries[g_query_index], 3, rgb(239, 74, 83));
    draw_text(fb, 1300, 184, "TRIANGLE SEARCH", 2, rgb(170, 179, 194));
    fill(fb, 90, 245, 1740, 5, rgb(49, 54, 66));
    for (i = 0; i < 7; ++i) {
        int n = i;
        if (n >= g_video_total) {
            fill(fb, 104, row_y + i * 92, 1708, 78, rgb(20, 23, 31));
            continue;
        }
        if (n == g_selected) fill(fb, 96, row_y + i * 92, 1720, 82, rgb(48, 35, 40));
        else fill(fb, 104, row_y + i * 92, 1708, 78, rgb(20, 23, 31));
        fill(fb, 128, row_y + 20 + i * 92, 8, 38, n == g_selected ? rgb(238, 55, 69) : rgb(76, 83, 96));
        draw_text(fb, 166, row_y + 12 + i * 92, g_videos[n].title, 3, rgb(243, 244, 247));
        draw_text(fb, 168, row_y + 52 + i * 92, g_videos[n].channel, 2, rgb(152, 163, 180));
        draw_text(fb, 1580, row_y + 44 + i * 92, g_videos[n].duration, 2, rgb(200, 206, 216));
    }
    fill(fb, 90, 940, 1740, 3, rgb(49, 54, 66));
    draw_text(fb, 104, 965, g_status, 2, rgb(235, 184, 96));
    draw_text(fb, 104, 1012, g_detail, 2, rgb(171, 183, 199));
    draw_text(fb, 1450, 1012, "UP DOWN SELECT", 2, rgb(130, 143, 160));
}

int main(int argc, char **argv) {
    int running = 1;
    uint32_t previous = 0;
    (void)argc; (void)argv;
    setvbuf(stdout, NULL, _IONBF, 0);
    (void)init_user();
    if (init_video() != 0) { fprintf(stderr, "Video output unavailable.\n"); shutdown_video(); return 1; }
    (void)init_controller();
    init_audio();
    if (init_net() == 0) (void)load_feed();
    else (void)snprintf(g_status, sizeof(g_status), "HTTPS INITIALIZATION FAILED");
    while (running) {
        uint32_t buttons = read_buttons();
        uint32_t pressed = buttons & ~previous;
        previous = buttons;
        if (pressed & ORBIS_PAD_BUTTON_OPTIONS) running = 0;
        if (pressed & ORBIS_PAD_BUTTON_UP) { if (g_selected > 0) --g_selected; }
        if (pressed & ORBIS_PAD_BUTTON_DOWN) { if (g_selected + 1 < g_video_total) ++g_selected; }
        if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
            g_query_index = (g_query_index + 1) % 3;
            g_selected = 0;
            (void)load_feed();
            (void)snprintf(g_detail, sizeof(g_detail), "CROSS LOADS STREAM AND SPONSORBLOCK");
        }
        if (pressed & ORBIS_PAD_BUTTON_CROSS) fetch_selected_details();
        render_screen();
        present_frame();
        sceKernelUsleep(FRAME_INTERVAL_US);
    }
    shutdown_net();
    shutdown_audio();
    shutdown_controller();
    shutdown_video();
    return 0;
}
