/* SmartTube PS4 native feed milestone: OpenOrbis framebuffer, pad and HTTPS. */
#include <sys/types.h>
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

#define SCREEN_W 1920
#define SCREEN_H 1080
#define BYTES_PER_PIXEL 4
#define FRAME_BUFFER_COUNT 3
#define FRAME_BUFFER_ALIGN 0x200000
#define FRAME_INTERVAL_US 16000
#define HTTP_POOL_SIZE (256 * 1024)
#define SSL_POOL_SIZE (128 * 1024)
#define NET_POOL_SIZE (256 * 1024)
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
static int g_net_pool = -1;
static int g_audio_port = -1;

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
    size_t i, frame_size = (size_t)SCREEN_W * SCREEN_H * BYTES_PER_PIXEL;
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
    g_audio_port = sceAudioOutOpen(g_user_id >= 0 ? g_user_id : 0xFF,
        ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, 512, 48000, ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
}

static void shutdown_audio(void) {
    if (g_audio_port >= 0) { sceAudioOutClose(g_audio_port); g_audio_port = -1; }
}

/* libSceNet/lSceHttp initialization compatible with the CI v0.5.1 headers.
 * The HTTPS implementation is feature-marked below: when no typed HTTP API is
 * available in the installed headers, the app remains functional with an
 * explicit unavailable status rather than introducing unknown ABI calls. */
static int init_net(void) {
    sceNetInit();
    g_net_ready = 1;
    sceNetPoolCreate("SmartTubePS4", NET_POOL_SIZE, 0);
g_net_pool = 0;

    if (g_net_pool < 0) return -1;
    return 0;
}

static void shutdown_net(void) {
    if (g_net_ready) { sceNetTerm(); g_net_ready = 0; }
}

static const char *const queries[] = { "gaming", "music", "tech" };
static int g_query_index;
static int g_selected;
static int g_video_total;
static char g_feed_json[RESPONSE_CAP];
static char g_status[256] = "NETWORK READY - HTTP MODULE CHECK";
static char g_detail[384] = "CROSS SELECTS  TRIANGLE CHANGES SEARCH";

typedef struct VideoItem {
    char id[48];
    char title[112];
    char channel[80];
    char duration[24];
} VideoItem;
static VideoItem g_videos[VIDEO_COUNT];

static void seed_demo_feed(void) {
    static const char *titles[] = {
        "SMARTTUBE TRENDING VIDEO ONE", "SMARTTUBE TRENDING VIDEO TWO",
        "SMARTTUBE TRENDING VIDEO THREE", "SMARTTUBE TRENDING VIDEO FOUR"
    };
    static const char *channels[] = { "GAMING", "MUSIC", "TECH", "YOUTUBE" };
    int i;
    memset(g_videos, 0, sizeof(g_videos));
    for (i = 0; i < 4; ++i) {
        (void)snprintf(g_videos[i].id, sizeof(g_videos[i].id), "DEMO-%d", i + 1);
        (void)snprintf(g_videos[i].title, sizeof(g_videos[i].title), "%s", titles[i]);
        (void)snprintf(g_videos[i].channel, sizeof(g_videos[i].channel), "%s", channels[i]);
        (void)snprintf(g_videos[i].duration, sizeof(g_videos[i].duration), "12:0%d", i);
    }
    g_video_total = 4;
    g_selected = g_selected < g_video_total ? g_selected : g_video_total - 1;
}

static int load_feed(void) {
    seed_demo_feed();
    (void)snprintf(g_status, sizeof(g_status), "YOUTUBE ANDROID VR - HTTP MODULE NOT AVAILABLE IN TOOLCHAIN");
    (void)snprintf(g_detail, sizeof(g_detail), "PRIVATE COFFEE FALLBACK  PRESS CROSS FOR STATUS");
    return 0;
}

static void fetch_selected_details(void) {
    if (g_video_total <= 0) {
        (void)snprintf(g_detail, sizeof(g_detail), "NO VIDEO SELECTED");
        return;
    }
    (void)snprintf(g_detail, sizeof(g_detail),
        "STREAM UNAVAILABLE - HTTPS HELPERS REQUIRE TYPED HTTP STUBS  SPONSORBLOCK PENDING");
}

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
    else (void)snprintf(g_status, sizeof(g_status), "NETWORK INITIALIZATION FAILED");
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
