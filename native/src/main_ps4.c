/* SmartTubePS4 native UI and feed client. */
#include <sys/types.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <time.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>
#include "ps4_ime_dialog.h"

#include "feed.h"
#include "ps4_http_transport.h"
#include "thumbnail_decode.h"
#include "thumbnail_queue.h"
#include "player_view.h"

#define SCREEN_W 1920
#define SCREEN_H 1080
#define TV_SAFE_HORIZONTAL 64
#define TV_SAFE_VERTICAL 44
#define TV_SIDEBAR_WIDTH 380
#define TV_CARD_WIDTH 430
#define TV_CARD_HEIGHT 242
#define TV_CARD_GAP 32
#define TV_CARD_X0 (TV_SIDEBAR_WIDTH + TV_SAFE_HORIZONTAL)
#define TV_CARD_X1 (TV_CARD_X0 + TV_CARD_WIDTH + TV_CARD_GAP)
#define TV_CARD_X2 (TV_CARD_X1 + TV_CARD_WIDTH + TV_CARD_GAP)
#define TV_SIDEBAR_ROW_START 188
#define TV_SIDEBAR_ROW_STEP 56
#define TV_SIDEBAR_ROW_HEIGHT 50
#define TV_FOOTER_Y 1020
#if (TV_CARD_X2 + TV_CARD_WIDTH) > (SCREEN_W - TV_SAFE_HORIZONTAL)
#error "TV cards exceed the horizontal overscan safe area"
#endif
#if (TV_SIDEBAR_ROW_START + 13 * TV_SIDEBAR_ROW_STEP + TV_SIDEBAR_ROW_HEIGHT) > (SCREEN_H - TV_SAFE_VERTICAL)
#error "Sidebar rows exceed the vertical overscan safe area"
#endif
#if (TV_FOOTER_Y + 7) > (SCREEN_H - TV_SAFE_VERTICAL)
#error "Footer exceeds the vertical overscan safe area"
#endif
#define FRAME_BUFFER_COUNT 3
#define FRAME_BUFFER_ALIGN 0x200000
#define FRAME_INTERVAL_US 16000
#define OPAQUE 0x80000000u
#define MAX_VIDEOS 24
#define TITLE_CAPACITY 128
#define STATUS_CAPACITY 160
#define VISIBLE_ROWS 8
#define VIDEO_PIXEL_FORMAT 0x80000000u
#define VIDEO_TILING_LINEAR 1
#define VIDEO_ASPECT_RATIO_16_9 0

typedef struct {
 char id[32]; char title[TITLE_CAPACITY]; char channel[INNERTUBE_CHANNEL_CAP];
 char views[INNERTUBE_STAT_CAP]; char published_time[INNERTUBE_STAT_CAP]; char duration[INNERTUBE_DURATION_CAP];
 char thumbnail_url[INNERTUBE_THUMBNAIL_CAP];
 uint8_t *thumb_pixels; int thumb_w, thumb_h;
} VideoItem;
static VideoItem g_videos[MAX_VIDEOS];
static innertube_result_t g_results;
static feed_diag_t g_diag;
static int g_video_count, g_selected, g_scroll, g_search_index;
static int g_pad_handle = -1;
static int g_sidebar_selected;
static int g_focus_sidebar;
static int g_search_focus, g_search_overlay;
static int g_keyboard_row, g_keyboard_col;
static char g_search_text[128];
static int g_setting_selected, g_safe_area_enabled=1, g_show_debug_hud=1, g_default_quality;
static char g_custom_search[128];
static thumbnail_queue_t g_thumb_queue;
static OrbisPthreadMutex g_thumb_mutex;
static OrbisPthread g_thumb_thread;
static int g_thumb_mutex_ready, g_thumb_thread_started, g_thumb_running;
static int g_thumb_page=-1;
static int g_pad_initialized;
static char g_status[STATUS_CAPACITY] = "STARTING";
static char g_player_status[STATUS_CAPACITY] = "";
static player_view_t g_native_player;
/* Screen 0 is a real search: browseId FEtrending is a hard 400 on ANDROID_VR. */
static const char *g_searches[] = {
    "trending videos", "YouTube Shorts", "kids videos", "sports highlights",
    "live streams", "gaming videos", "latest news", "music videos",
    "YouTube channels", "subscription videos", "watch history",
    "YouTube playlists", "my YouTube videos", "YouTube settings"
};
static const char *g_nav_labels[] = {
    "Home", "Shorts", "Kids", "Sports", "LIVE", "Gaming", "News",
    "Music", "Channels", "Subscriptions", "History", "Playlists",
    "My videos", "Settings"
};
static int32_t g_user_id = -1, g_video_handle = -1;
static void *g_video_mem;
static off_t g_video_mem_offset;
static size_t g_video_mem_size;
static uint32_t *g_frames[FRAME_BUFFER_COUNT];
static int g_frame_index;
static int64_t g_flip_arg;

/* A held direction moves once immediately, then repeats at a couch-friendly
   cadence. Counts are frame-based because the UI loop is fixed-rate. */
#define NAV_REPEAT_DELAY_FRAMES 22
#define NAV_REPEAT_INTERVAL_FRAMES 7
static uint32_t g_nav_hold[4];

#define THUMBNAIL_ENCODED_CAP (512u * 1024u)
#define THUMBNAIL_VISIBLE_COUNT 6

static void draw_thumbnail_scaled(uint32_t *fb,int x,int y,int w,int h,
                                  const uint8_t *rgba,int src_w,int src_h) {
    int dx,dy;
    if(!rgba || src_w<=0 || src_h<=0) return;
    for(dy=0;dy<h;dy++) {
        int sy=(dy*src_h)/h;
        for(dx=0;dx<w;dx++) {
            int sx=(dx*src_w)/w;
            const uint8_t *p=rgba+((size_t)sy*(size_t)src_w+(size_t)sx)*4u;
            {
                int corner=10, cx=dx, cy=dy, outside=0;
                if(dx<corner && dy<corner) { cx=corner-1-dx; cy=corner-1-dy; }
                else if(dx>=w-corner && dy<corner) { cx=dx-(w-corner); cy=corner-1-dy; }
                else if(dx<corner && dy>=h-corner) { cx=corner-1-dx; cy=dy-(h-corner); }
                else if(dx>=w-corner && dy>=h-corner) { cx=dx-(w-corner); cy=dy-(h-corner); }
                if((dx<corner || dx>=w-corner) && (dy<corner || dy>=h-corner) &&
                   cx*cx+cy*cy>=corner*corner) outside=1;
                if(!outside && x+dx>=0 && y+dy>=0 && x+dx<SCREEN_W && y+dy<SCREEN_H)
                    fb[(size_t)(y+dy)*SCREEN_W+(size_t)(x+dx)]=OPAQUE|((uint32_t)p[0]<<16)|
                        ((uint32_t)p[1]<<8)|(uint32_t)p[2];
            }
        }
    }
}
static void fetch_feed(void);
static void render(void);

static void *thumbnail_worker_main(void *unused) {
    (void)unused;
    for(;;) {
        thumbnail_job_t job;
        int have_job;
        uint8_t *encoded=NULL, *decoded=NULL;
        size_t encoded_size=0;
        int width=0,height=0,i;
        scePthreadMutexLock(&g_thumb_mutex);
        if(!g_thumb_running) { scePthreadMutexUnlock(&g_thumb_mutex); break; }
        have_job=thumbnail_queue_pop(&g_thumb_queue,&job);
        scePthreadMutexUnlock(&g_thumb_mutex);
        if(!have_job) { (void)sceKernelUsleep(12000); continue; }
        encoded=(uint8_t *)malloc(THUMBNAIL_ENCODED_CAP);
        if(encoded &&
           smarttube_thumbnail_http_get(job.url,encoded,THUMBNAIL_ENCODED_CAP,&encoded_size)==0 &&
           smarttube_thumbnail_decode_jpeg(encoded,encoded_size,&decoded,&width,&height)==0) {
            scePthreadMutexLock(&g_thumb_mutex);
            for(i=0;i<g_video_count;i++) {
                if(strcmp(g_videos[i].id,job.video_id)==0 && !g_videos[i].thumb_pixels) {
                    g_videos[i].thumb_pixels=decoded;
                    g_videos[i].thumb_w=width;
                    g_videos[i].thumb_h=height;
                    decoded=NULL;
                    break;
                }
            }
            scePthreadMutexUnlock(&g_thumb_mutex);
        }
        if(decoded) smarttube_thumbnail_free(decoded);
        free(encoded);
    }
    return NULL;
}
static int thumbnail_worker_start(void) {
    if(!g_thumb_mutex_ready) {
        if(scePthreadMutexInit(&g_thumb_mutex,NULL,"stb_thumbq")!=0) return -1;
        g_thumb_mutex_ready=1;
        thumbnail_queue_init(&g_thumb_queue);
    }
    if(g_thumb_thread_started) return 0;
    scePthreadMutexLock(&g_thumb_mutex); g_thumb_running=1; scePthreadMutexUnlock(&g_thumb_mutex);
    if(scePthreadCreate(&g_thumb_thread,NULL,thumbnail_worker_main,NULL,"stb_thumb")!=0) {
        scePthreadMutexLock(&g_thumb_mutex); g_thumb_running=0; scePthreadMutexUnlock(&g_thumb_mutex);
        return -1;
    }
    g_thumb_thread_started=1;
    return 0;
}
static void thumbnail_queue_visible(void) {
    int i, first=(g_selected/THUMBNAIL_VISIBLE_COUNT)*THUMBNAIL_VISIBLE_COUNT;
    int page=g_selected/THUMBNAIL_VISIBLE_COUNT;
    if(thumbnail_worker_start()!=0 || page==g_thumb_page) return;
    scePthreadMutexLock(&g_thumb_mutex);
    thumbnail_queue_init(&g_thumb_queue);
    g_thumb_page=page;
    for(i=first;i<g_video_count && i<first+THUMBNAIL_VISIBLE_COUNT;i++) {
        char url[INNERTUBE_THUMBNAIL_CAP];
        if(g_videos[i].thumb_pixels) continue;
        (void)snprintf(url,sizeof(url),"https://i.ytimg.com/vi/%s/mqdefault.jpg",g_videos[i].id);
        (void)thumbnail_queue_push(&g_thumb_queue,g_videos[i].id,url);
    }
    scePthreadMutexUnlock(&g_thumb_mutex);
}
static void thumbnail_worker_stop(void) {
    int i;
    if(g_thumb_thread_started) {
        scePthreadMutexLock(&g_thumb_mutex); g_thumb_running=0; scePthreadMutexUnlock(&g_thumb_mutex);
        (void)scePthreadJoin(g_thumb_thread,NULL);
        g_thumb_thread_started=0;
    }
    if(g_thumb_mutex_ready) {
        scePthreadMutexLock(&g_thumb_mutex);
        for(i=0;i<g_video_count;i++) { smarttube_thumbnail_free(g_videos[i].thumb_pixels); g_videos[i].thumb_pixels=NULL; }
        scePthreadMutexUnlock(&g_thumb_mutex);
        (void)scePthreadMutexDestroy(&g_thumb_mutex);
        g_thumb_mutex_ready=0;
    }
}
static int append_utf8(char *out,size_t cap,size_t *used,uint32_t cp) {
    uint8_t b[4]; size_t n=0,i;
    if(cp<=0x7f) { b[0]=(uint8_t)cp; n=1; }
    else if(cp<=0x7ff) { b[0]=(uint8_t)(0xc0|(cp>>6)); b[1]=(uint8_t)(0x80|(cp&0x3f)); n=2; }
    else if(cp<=0xffff && !(cp>=0xd800 && cp<=0xdfff)) {
        b[0]=(uint8_t)(0xe0|(cp>>12)); b[1]=(uint8_t)(0x80|((cp>>6)&0x3f)); b[2]=(uint8_t)(0x80|(cp&0x3f)); n=3;
    } else if(cp<=0x10ffff) {
        b[0]=(uint8_t)(0xf0|(cp>>18)); b[1]=(uint8_t)(0x80|((cp>>12)&0x3f)); b[2]=(uint8_t)(0x80|((cp>>6)&0x3f)); b[3]=(uint8_t)(0x80|(cp&0x3f)); n=4;
    } else return 0;
    if(*used+n>=cap) return 0;
    for(i=0;i<n;i++) out[(*used)++]=(char)b[i];
    out[*used]='\0';
    return 1;
}
static const char *g_keyboard_rows[]={"1234567890","QWERTYUIOP","ASDFGHJKL","ZXCVBNM<"};
static const int g_keyboard_row_lengths[]={10,10,9,8,3};
static void open_search_dialog(void) {
    g_search_overlay=1; g_focus_sidebar=0; g_search_focus=0;
    g_keyboard_row=0; g_keyboard_col=0;
    snprintf(g_search_text,sizeof(g_search_text),"%s",g_custom_search);
}
static void submit_search_query(void) {
    if(g_search_text[0]) {
        snprintf(g_custom_search,sizeof(g_custom_search),"%s",g_search_text);
        g_search_index=0; g_sidebar_selected=0; g_search_overlay=0; fetch_feed();
    }
}
static void search_move(int dx,int dy) {
    int row=g_keyboard_row+dy, col=g_keyboard_col+dx;
    if(row<0)row=0; if(row>4)row=4;
    if(col<0)col=0; if(col>=g_keyboard_row_lengths[row])col=g_keyboard_row_lengths[row]-1;
    g_keyboard_row=row; g_keyboard_col=col;
}
static void search_activate(void) {
    if(g_keyboard_row==4) {
        size_t n=strlen(g_search_text);
        if(g_keyboard_col==0) { if(n+1<sizeof(g_search_text)){g_search_text[n]=' ';g_search_text[n+1]='\0';} }
        else if(g_keyboard_col==1) { if(n)g_search_text[n-1]='\0'; }
        else submit_search_query();
    } else {
        char key=g_keyboard_rows[g_keyboard_row][g_keyboard_col];
        size_t n=strlen(g_search_text);
        if(key=='<'){if(n)g_search_text[n-1]='\0';}
        else if(n+1<sizeof(g_search_text)){g_search_text[n]=key;g_search_text[n+1]='\0';}
    }
}

static uint32_t navigation_events(uint32_t buttons, uint32_t previous) {
    static const uint32_t directions[4] = {
        ORBIS_PAD_BUTTON_LEFT, ORBIS_PAD_BUTTON_RIGHT,
        ORBIS_PAD_BUTTON_UP, ORBIS_PAD_BUTTON_DOWN
    };
    uint32_t events = 0;
    int i;
    for (i = 0; i < 4; ++i) {
        uint32_t bit = directions[i];
        if (!(buttons & bit)) {
            g_nav_hold[i] = 0;
            continue;
        }
        if (!(previous & bit)) {
            g_nav_hold[i] = 1;
            events |= bit;
            continue;
        }
        if (g_nav_hold[i] < UINT32_MAX) ++g_nav_hold[i];
        if (g_nav_hold[i] >= NAV_REPEAT_DELAY_FRAMES &&
            ((g_nav_hold[i] - NAV_REPEAT_DELAY_FRAMES) % NAV_REPEAT_INTERVAL_FRAMES) == 0)
            events |= bit;
    }
    return events;
}

static void init_user(void) {
    OrbisUserServiceInitializeParams p;
    memset(&p, 0, sizeof(p)); p.priority = 0x2BC;
    (void)sceUserServiceInitialize(&p);
    if (sceUserServiceGetInitialUser(&g_user_id) != 0 || g_user_id < 0) g_user_id = -1;
}
static void init_controller(void) {
    if (!g_pad_initialized) {
        if (scePadInit() == 0) g_pad_initialized = 1;
    }
    if (g_pad_initialized && g_user_id >= 0 && g_pad_handle < 0)
        g_pad_handle = scePadOpen(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
}
static void shutdown_controller(void) {
    if (g_pad_handle >= 0) {
        (void)scePadClose(g_pad_handle);
        g_pad_handle = -1;
    }
}
static void shutdown_video(void) {
    if (g_video_handle >= 0) { (void)sceVideoOutUnregisterBuffers(g_video_handle, 0); (void)sceVideoOutClose(g_video_handle); g_video_handle = -1; }
    if (g_video_mem) { (void)sceKernelMunmap(g_video_mem, g_video_mem_size); g_video_mem = NULL; }
    if (g_video_mem_size) { (void)sceKernelReleaseDirectMemory(g_video_mem_offset, g_video_mem_size); g_video_mem_size = 0; }
}
static int init_video(void) {
    const size_t fs = (size_t)SCREEN_W * SCREEN_H * 4;
    OrbisVideoOutBufferAttribute a;
    int32_t rc; size_t i;
    g_video_handle = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, NULL);
    if (g_video_handle < 0) return -1;
    g_video_mem_size = ((fs * FRAME_BUFFER_COUNT + FRAME_BUFFER_ALIGN - 1) / FRAME_BUFFER_ALIGN) * FRAME_BUFFER_ALIGN;
    rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), g_video_mem_size, FRAME_BUFFER_ALIGN, 3, &g_video_mem_offset);
    if (rc < 0) { shutdown_video(); return -1; }
    rc = sceKernelMapDirectMemory(&g_video_mem, g_video_mem_size, 0x33, 0, g_video_mem_offset, FRAME_BUFFER_ALIGN);
    if (rc < 0) { g_video_mem = NULL; shutdown_video(); return -1; }
    memset(g_video_mem, 0, g_video_mem_size);
    for (i = 0; i < FRAME_BUFFER_COUNT; ++i) g_frames[i] = (uint32_t *)((uint8_t *)g_video_mem + fs * i);
    sceVideoOutSetBufferAttribute(&a, VIDEO_PIXEL_FORMAT, VIDEO_TILING_LINEAR, VIDEO_ASPECT_RATIO_16_9, SCREEN_W, SCREEN_H, SCREEN_W);
    rc = sceVideoOutRegisterBuffers(g_video_handle, 0, (void *const *)g_frames, FRAME_BUFFER_COUNT, &a);
    if (rc < 0) { shutdown_video(); return -1; }
    return 0;
}

static int add_video(const innertube_video_t *item) {
    VideoItem *v;
    int i;
    if (!item || !item->video_id[0] || strlen(item->video_id)>=sizeof(g_videos[0].id) || g_video_count>=MAX_VIDEOS) return 0;

    /* InnerTube can repeat the same renderer in continuation/overlapping
       sections. Do not show the same YouTube video twice in one rail. */
    for (i = 0; i < g_video_count; ++i) {
        if (strcmp(g_videos[i].id, item->video_id) == 0) return 0;
    }

    v=&g_videos[g_video_count++];
    memset(v,0,sizeof(*v));
    snprintf(v->id,sizeof(v->id),"%s",item->video_id);
    snprintf(v->title,sizeof(v->title),"%s",item->title[0]?item->title:"YOUTUBE VIDEO");
    snprintf(v->channel,sizeof(v->channel),"%s",item->channel);
    snprintf(v->views,sizeof(v->views),"%s",item->view_count);
    snprintf(v->published_time,sizeof(v->published_time),"%s",item->published_time);
    snprintf(v->duration,sizeof(v->duration),"%s",item->duration);
    snprintf(v->thumbnail_url,sizeof(v->thumbnail_url),"%s",item->thumbnail_url);
    return 1;
}
/* Cross opens the packaged, known-good local H.264/AAC test clip in
   the native AvPlayer view. The selected card and scroll state stay in the
   grid globals, so Circle returns to the exact browse position. */
static int launch_selected_video(void) {
    int rc;
    if (g_selected < 0 || g_selected >= g_video_count) {
        snprintf(g_player_status, sizeof(g_player_status), "NO VIDEO SELECTED");
        return -1;
    }
    snprintf(g_player_status, sizeof(g_player_status), "OPENING LOCAL NATIVE TEST CLIP");
    rc = player_view_start(&g_native_player, "/app0/assets/test.mp4");
    if (rc != 0) {
        snprintf(g_player_status, sizeof(g_player_status), "PLAYER INIT FAILED - HUD FALLBACK");
    }
    return rc;
}

static void fetch_feed(void) {
    int32_t i;
    if(g_thumb_mutex_ready) {
        int old;
        scePthreadMutexLock(&g_thumb_mutex);
        thumbnail_queue_init(&g_thumb_queue);
        g_thumb_page=-1;
        for(old=0;old<g_video_count;old++) {
            smarttube_thumbnail_free(g_videos[old].thumb_pixels);
            g_videos[old].thumb_pixels=NULL;
        }
        g_video_count=0;
        scePthreadMutexUnlock(&g_thumb_mutex);
    } else { g_video_count=0; g_thumb_page=-1; }
    g_selected=g_scroll=0;
    g_status[0]='\0';
    (void)feed_fetch_search(smarttube_http_transport(),
        g_custom_search[0]?g_custom_search:g_searches[g_search_index],
        &g_results, &g_diag);
    if(g_thumb_mutex_ready) scePthreadMutexLock(&g_thumb_mutex);
    for (i=0;i<g_results.count&&g_video_count<MAX_VIDEOS;++i)
        (void)add_video(&g_results.items[i]);
    if(g_thumb_mutex_ready) scePthreadMutexUnlock(&g_thumb_mutex);
    (void)feed_format_status(&g_diag, g_status, sizeof(g_status));
    thumbnail_queue_visible();
}

/* Compact 5x7 font glyphs: digits, letters, and the punctuation the status
   line needs (= _ > < : / . ? -). Column-major, bit 0 is the top row. */
static const uint8_t font[44][5]={{62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},{24,20,18,127,16},{39,69,69,69,57},{62,73,73,73,50},{1,113,9,5,3},{54,73,73,73,54},{38,73,73,73,62},{126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},{7,8,112,8,7},{97,81,73,69,67},{0,54,54,0,0},{32,16,8,4,2},{0,96,96,0,0},{2,1,81,9,6},{20,20,20,20,20},{64,64,64,64,64},{0,0,17,10,4},{4,10,17,0,0}};
static uint32_t rgb(int r,int g,int b){return OPAQUE|((uint32_t)r<<16)|((uint32_t)g<<8)|(uint32_t)b;}
static void pixel(uint32_t *fb,int x,int y,uint32_t c){if(x>=0&&y>=0&&x<SCREEN_W&&y<SCREEN_H)fb[(size_t)y*SCREEN_W+x]=c;}
static void fill(uint32_t *fb,int x,int y,int w,int h,uint32_t c){int a,b;for(b=y;b<y+h;b++)for(a=x;a<x+w;a++)pixel(fb,a,b,c);}
static void text(uint32_t *fb,int x,int y,const char *s,int scale,uint32_t c){for(;*s;s++,x+=6*scale){int k=-1,a,b;unsigned char ch=(unsigned char)*s;if(ch>='0'&&ch<='9')k=ch-'0';else if(ch>='A'&&ch<='Z')k=10+ch-'A';else if(ch>='a'&&ch<='z')k=10+ch-'a';else if(ch==':')k=36;else if(ch=='/')k=37;else if(ch=='.')k=38;else if(ch=='?')k=39;else if(ch=='=')k=40;else if(ch=='_')k=41;else if(ch=='>')k=42;else if(ch=='<')k=43;if(ch=='-'){fill(fb,x,y+3*scale,4*scale,scale,c);continue;}if(k<0)continue;for(a=0;a<5;a++)for(b=0;b<7;b++)if(font[k][a]&(1u<<b))fill(fb,x+a*scale,y+b*scale,scale,scale,c);}}
/* Draw text without allowing any glyph pixel to escape its card's right edge. */
static void text_clipped(uint32_t *fb,int x,int y,const char *s,int scale,
                         uint32_t color,int clip_right) {
    for(;*s && x<clip_right;s++,x+=6*scale) {
        int k=-1,a,b;
        unsigned char ch=(unsigned char)*s;
        if(ch>='0'&&ch<='9') k=ch-'0';
        else if(ch>='A'&&ch<='Z') k=10+ch-'A';
        else if(ch>='a'&&ch<='z') k=10+ch-'a';
        else if(ch==':') k=36;
        else if(ch=='/') k=37;
        else if(ch=='.') k=38;
        else if(ch=='?') k=39;
        else if(ch=='=') k=40;
        else if(ch=='_') k=41;
        else if(ch=='>') k=42;
        else if(ch=='<') k=43;
        if(ch=='-') {
            int width=4*scale;
            if(x+width>clip_right) width=clip_right-x;
            if(width>0) fill(fb,x,y+3*scale,width,scale,color);
            continue;
        }
        if(k<0) continue;
        for(a=0;a<5;a++) for(b=0;b<7;b++) if(font[k][a]&(1u<<b)) {
            int px=x+a*scale, width=scale;
            if(px+width>clip_right) width=clip_right-px;
            if(width>0) fill(fb,px,y+b*scale,width,scale,color);
        }
    }
}
static void draw_circle(uint32_t *fb,int cx,int cy,int radius,uint32_t color);
static int draw_ellipsis(uint32_t *fb,int x,int y,const char *value,int scale,uint32_t color,int right) {
    char out[160]; int max=(right-x)/(6*scale); size_t n=strlen(value),keep;
    if(max<=0)return 0;
    if(n<=(size_t)max){text_clipped(fb,x,y,value,scale,color,right);return (int)n*6*scale;}
    if(max<=3)return 0;
    keep=(size_t)max-3;
    while(keep>0 && value[keep]!=' ' && value[keep-1]!=' ')--keep;
    if(!keep)keep=(size_t)max-3;
    if(keep>sizeof(out)-4)keep=sizeof(out)-4;
    memcpy(out,value,keep);out[keep]='.';out[keep+1]='.';out[keep+2]='.';out[keep+3]='\0';
    text_clipped(fb,x,y,out,scale,color,right);return (int)(keep+3)*6*scale;
}
static void compact_stats(const char *src,char *out,size_t cap,int published) {
    char num[32];size_t n=0;const char *p=src;char *end;double v;
    while(*p&&n+1<sizeof(num)&&((*p>='0'&&*p<='9')||*p=='.'||(!published&&*p==','))){if(*p!=',')num[n++]=*p;p++;}
    num[n]='\0';
    if(!n){snprintf(out,cap,"%s",src);return;}
    v=strtod(num,&end);
    if(published) {
        if(strstr(p,"year"))snprintf(out,cap,"%.0f yr ago",v);
        else if(strstr(p,"month"))snprintf(out,cap,"%.0f mo ago",v);
        else if(strstr(p,"week"))snprintf(out,cap,"%.0f wk ago",v);
        else if(strstr(p,"day"))snprintf(out,cap,"%.0f d ago",v);
        else if(strstr(p,"hour"))snprintf(out,cap,"%.0f hr ago",v);
        else if(strstr(p,"minute"))snprintf(out,cap,"%.0f min ago",v);
        else snprintf(out,cap,"%s",src);
    } else {
        char suffix=0;
        while(*p==' ')p++;
        if(*p=='K'||*p=='k'||*p=='M'||*p=='m'||*p=='B'||*p=='b')suffix=(char)(*p>='a'&&*p<='z'?*p-32:*p);
        if(!suffix){if(v>=1000000000.0){v/=1000000000.0;suffix='B';}else if(v>=1000000.0){v/=1000000.0;suffix='M';}else if(v>=1000.0){v/=1000.0;suffix='K';}}
        if(suffix)snprintf(out,cap,"%.1f%c views",v,suffix);else snprintf(out,cap,"%.0f views",v);
    }
}
static void draw_card_metadata(uint32_t *fb,int x,int y,const VideoItem *item,int right) {
    char views[64],date[48];const char *parts[3];int i,cursor=x,w;uint32_t c=rgb(150,150,150);
    compact_stats(item->views,views,sizeof(views),0);compact_stats(item->published_time,date,sizeof(date),1);
    parts[0]=item->channel;parts[1]=views;parts[2]=date;
    for(i=0;i<3;i++){if(!parts[i][0]||cursor>=right)continue;
        if(i){draw_circle(fb,cursor+5,y+7,2,c);cursor+=14;}
        w=draw_ellipsis(fb,cursor,y,parts[i],2,c,right);cursor+=w;if(cursor>=right)break;}
}
static void draw_wrapped_clipped(uint32_t *fb,int x,int y,const char *s,int max_chars,int max_lines,int scale,uint32_t color,int clip_right) {
    int line=0;const char *p=s;
    while(*p&&line<max_lines){char chunk[64];int n=0,last=-1;
        while(p[n]&&n<max_chars&&n<(int)sizeof(chunk)-1){if(p[n]==' ')last=n;n++;}
        if(p[n]&&last>0)n=last;
        while(n>0&&p[n-1]==' ')n--;
        if(!n){p++;continue;}
        memcpy(chunk,p,(size_t)n);chunk[n]='\0';
        text_clipped(fb,x,y+line*29,chunk,scale,color,clip_right);
        p+=n;while(*p==' ')p++;line++;
    }
}
static void draw_wrapped(uint32_t *fb,int x,int y,const char *s,int max_chars,int max_lines,int scale,uint32_t color) {
    int line=0;
    const char *p=s;
    while(*p && line<max_lines) {
        char chunk[64];
        int n=0;
        while(p[n] && n<max_chars && n<(int)sizeof(chunk)-1) n++;
        if(n==0) break;
        if(p[n] && n==max_chars) {
            int cut=n;
            while(cut>0 && p[cut]!=' ' && p[cut-1]!=' ') cut--;
            if(cut>0) n=cut;
        }
        memcpy(chunk,p,(size_t)n); chunk[n]='\0';
        text(fb,x,y+line*24,chunk,scale,color);
        p+=n; while(*p==' ') p++;
        line++;
    }}
static void draw_play_mark(uint32_t *fb, int cx, int cy, uint32_t color) {
    int row;
    for (row = 0; row < 28; ++row) {
        int width = row < 14 ? row * 2 + 2 : (27 - row) * 2 + 2;
        fill(fb, cx - 10 + (28 - width) / 2, cy - 14 + row, width, 1, color);
    }
}

static void draw_circle(uint32_t *fb,int cx,int cy,int radius,uint32_t color) {
    int x,y;
    for(y=-radius;y<=radius;y++) for(x=-radius;x<=radius;x++)
        if(x*x+y*y<=radius*radius) pixel(fb,cx+x,cy+y,color);
}
static void draw_nav_icon(uint32_t *fb,int x,int y,int index,uint32_t color) {
    /* Small, high-contrast geometric glyphs; kept primitive for the PS4 framebuffer. */
    switch(index) {
        case 0: fill(fb,x+3,y+8,18,13,color); fill(fb,x,y+5,24,3,color); break;
        case 1: draw_play_mark(fb,x+12,y+12,color); break;
        case 2: draw_circle(fb,x+12,y+9,7,color); fill(fb,x+4,y+17,16,3,color); break;
        case 3: fill(fb,x+2,y+3,20,17,color); fill(fb,x+10,y,4,23,rgb(211,47,47)); break;
        case 4: draw_circle(fb,x+12,y+11,9,color); draw_circle(fb,x+12,y+11,4,rgb(211,47,47)); break;
        case 5: fill(fb,x+2,y+3,20,17,color); fill(fb,x+8,y+7,8,9,rgb(211,47,47)); break;
        case 6: fill(fb,x+2,y+2,20,20,color); fill(fb,x+6,y+6,12,2,rgb(211,47,47)); fill(fb,x+6,y+11,12,2,rgb(211,47,47)); break;
        case 7: draw_circle(fb,x+12,y+11,9,color); fill(fb,x+10,y+2,4,18,rgb(211,47,47)); break;
        case 8: draw_circle(fb,x+6,y+8,4,color); draw_circle(fb,x+18,y+8,4,color); fill(fb,x+2,y+15,20,5,color); break;
        case 9: fill(fb,x+2,y+3,20,17,color); fill(fb,x+5,y+7,14,2,rgb(38,38,38)); fill(fb,x+5,y+12,14,2,rgb(38,38,38)); break;
        case 10: draw_circle(fb,x+12,y+11,10,color); fill(fb,x+11,y+4,2,8,rgb(38,38,38)); fill(fb,x+12,y+11,7,2,rgb(38,38,38)); break;
        case 11: fill(fb,x+2,y+3,20,3,color); fill(fb,x+2,y+10,20,3,color); fill(fb,x+2,y+17,20,3,color); break;
        case 12: fill(fb,x+1,y+5,22,14,color); draw_circle(fb,x+12,y+12,4,rgb(38,38,38)); break;
        case 13: draw_circle(fb,x+12,y+11,10,color); draw_circle(fb,x+12,y+11,4,rgb(38,38,38)); break;
        default: fill(fb,x+2,y+3,20,17,color); break;
    }
}
static void draw_round_rect(uint32_t *fb,int x,int y,int w,int h,int r,uint32_t c) {
    int yy,xx;
    if(r<1) { fill(fb,x,y,w,h,c); return; }
    fill(fb,x+r,y,w-2*r,h,c);
    fill(fb,x,y+r,r,h-2*r,c);
    fill(fb,x+w-r,y+r,r,h-2*r,c);
    for(yy=0;yy<r;yy++) for(xx=0;xx<r;xx++) {
        int dx=r-xx-1,dy=r-yy-1;
        if(dx*dx+dy*dy<=r*r) {
            pixel(fb,x+xx,y+yy,c); pixel(fb,x+w-1-xx,y+yy,c);
            pixel(fb,x+xx,y+h-1-yy,c); pixel(fb,x+w-1-xx,y+h-1-yy,c);
        }
    }
}
static void draw_cloud(uint32_t *fb,int cx,int cy,uint32_t color) {
    uint32_t face=rgb(55,55,55);
    draw_circle(fb,cx-28,cy+4,24,color);
    draw_circle(fb,cx,cy-8,32,color);
    draw_circle(fb,cx+31,cy+5,23,color);
    fill(fb,cx-48,cy+4,96,24,color);
    draw_circle(fb,cx-13,cy+4,3,face);
    draw_circle(fb,cx+13,cy+4,3,face);
    pixel(fb,cx-4,cy+16,face); pixel(fb,cx-3,cy+15,face);
    pixel(fb,cx-2,cy+14,face); pixel(fb,cx-1,cy+13,face);
    pixel(fb,cx,cy+13,face); pixel(fb,cx+1,cy+13,face);
    pixel(fb,cx+2,cy+14,face); pixel(fb,cx+3,cy+15,face);
    pixel(fb,cx+4,cy+16,face);
}
static void render(void) {
    uint32_t *fb=g_frames[g_frame_index];
    int row,col,first;
    const int card_w=TV_CARD_WIDTH, thumb_h=TV_CARD_HEIGHT;
    const int card_x[3]={TV_CARD_X0-(g_safe_area_enabled?0:TV_SAFE_HORIZONTAL),
                         TV_CARD_X1-(g_safe_area_enabled?0:TV_SAFE_HORIZONTAL),
                         TV_CARD_X2-(g_safe_area_enabled?0:TV_SAFE_HORIZONTAL)};
    const int shelf_y[2]={226,g_safe_area_enabled?654:610};
    if(!fb) return;
    fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(18,18,18));
    fill(fb,0,0,TV_SIDEBAR_WIDTH,SCREEN_H,rgb(38,38,38));

    draw_circle(fb,116,112,34,(g_focus_sidebar&&g_search_focus)?rgb(255,120,105):rgb(244,92,82));
    draw_circle(fb,109,105,11,rgb(255,255,255));
    draw_circle(fb,109,105,7,rgb(244,92,82));
    fill(fb,117,114,13,4,rgb(255,255,255));
    draw_circle(fb,292,112,34,rgb(225,88,143));
    draw_circle(fb,292,101,11,rgb(255,225,240));
    draw_circle(fb,292,99,7,rgb(225,88,143));
    fill(fb,273,112,38,20,rgb(255,225,240));
    fill(fb,279,115,26,12,rgb(225,88,143));
    fill(fb,64,164,252,1,rgb(70,70,70));

    for(col=0;col<14;col++) {
        int y=TV_SIDEBAR_ROW_START+col*TV_SIDEBAR_ROW_STEP;
        uint32_t fg=(col==g_sidebar_selected)?rgb(255,255,255):rgb(190,190,190);
        if(col==g_sidebar_selected)
            draw_round_rect(fb,TV_SAFE_HORIZONTAL,y,TV_SIDEBAR_WIDTH-2*TV_SAFE_HORIZONTAL,TV_SIDEBAR_ROW_HEIGHT,12,
                            g_focus_sidebar&&!g_search_focus?rgb(76,76,76):rgb(52,52,52));
        draw_nav_icon(fb,68,y+13,col,fg);
        text(fb,112,y+18,g_nav_labels[col],2,fg);
    }
    {
        time_t now=time(NULL);
        struct tm *tmv=localtime(&now);
        char clock_text[32]="--:--";
        char date_text[40]="";
        if(tmv) {
            (void)strftime(clock_text,sizeof(clock_text),"%I:%M %p",tmv);
            (void)strftime(date_text,sizeof(date_text),"%a %b %d",tmv);
            if(date_text[8]=='0') memmove(date_text+8,date_text+9,strlen(date_text+9)+1);
        }
        text(fb,1490,48,date_text,2,rgb(175,175,175));
        text(fb,1490,76,clock_text,2,rgb(245,245,245));
        draw_round_rect(fb,1782,48,72,72,16,rgb(220,45,55));
        text(fb,1803,68,"S",4,rgb(255,255,255));
    }

    if(!g_search_overlay && g_search_index!=13) {
    first=(g_selected/6)*6;
    for(row=0;row<2;row++) {
        int shelf_first=first+row*3;
        const char *shelf_title="MORE TO EXPLORE";
        if(row==0) shelf_title="RECOMMENDED";
        else if(g_search_index==2 || g_search_index==9) shelf_title="FOR THE FAMILY";
        else if(g_search_index==5) shelf_title="GAMING";
        else if(g_search_index==7) shelf_title="MUSIC";
        else if(g_search_index==3) shelf_title="SPORTS";
        else if(g_search_index==4) shelf_title="LIVE";
        text(fb,card_x[0],shelf_y[row]-56,shelf_title,3,rgb(245,245,245));
        for(col=0;col<3;col++) {
            int idx=shelf_first+col;
            int x=card_x[col],y=shelf_y[row];
            int selected=(idx==g_selected && !g_focus_sidebar);
            uint32_t edge=selected?rgb(255,255,255):rgb(48,48,48);
            if(idx>=g_video_count) continue;
            draw_round_rect(fb,x-3,y-3,card_w+6,thumb_h+6,13,edge);
            draw_round_rect(fb,x,y,card_w,thumb_h,10,rgb(30,30,30));
            {
                const uint8_t *thumb=NULL; int tw=0,th=0;
                if(g_thumb_mutex_ready) scePthreadMutexLock(&g_thumb_mutex);
                thumb=g_videos[idx].thumb_pixels; tw=g_videos[idx].thumb_w; th=g_videos[idx].thumb_h;
                if(g_thumb_mutex_ready) scePthreadMutexUnlock(&g_thumb_mutex);
                if(thumb) draw_thumbnail_scaled(fb,x,y,card_w,thumb_h,thumb,tw,th);
                else {
                    draw_round_rect(fb,x,y,card_w,thumb_h,10,rgb(42,42,42));
                    draw_play_mark(fb,x+card_w/2,y+thumb_h/2,rgb(220,55,65));
                }
            }
            if(g_videos[idx].duration[0] || g_search_index==4) {
                const char *badge_text=g_videos[idx].duration[0]?g_videos[idx].duration:"LIVE";
                int len=(int)strlen(badge_text);
                int bw=len*9+22;
                uint32_t badge_color=strcmp(badge_text,"LIVE")==0?rgb(205,35,45):rgb(12,12,12);
                draw_round_rect(fb,x+card_w-bw-10,y+thumb_h-36,bw,26,8,badge_color);
                text(fb,x+card_w-bw+1,y+thumb_h-29,badge_text,1,rgb(255,255,255));
            }
            draw_wrapped_clipped(fb,x,y+thumb_h+18,g_videos[idx].title,23,2,3,
                                  rgb(248,248,248),x+card_w);
            if(g_videos[idx].channel[0] || g_videos[idx].views[0] || g_videos[idx].published_time[0])
                draw_card_metadata(fb,x,y+thumb_h+78,&g_videos[idx],x+card_w);
        }
    }
    }
    if(g_search_overlay) {
        static const char *actions[]={"SPACE","BACKSPACE","SEARCH"};
        int kr,kc;
        text(fb,TV_CARD_X0,150,"SEARCH YOUTUBE",3,rgb(248,248,248));
        draw_round_rect(fb,TV_CARD_X0,205,TV_CARD_X2+TV_CARD_WIDTH-TV_CARD_X0,72,12,rgb(40,40,40));
        draw_ellipsis(fb,TV_CARD_X0+24,230,g_search_text[0]?g_search_text:"TYPE TO SEARCH",3,rgb(245,245,245),TV_CARD_X2+TV_CARD_WIDTH-24);
        for(kr=0;kr<4;kr++){int count=g_keyboard_row_lengths[kr],kw=104,gap=10,total=count*kw+(count-1)*gap,start=TV_CARD_X0+(1412-total)/2;
            for(kc=0;kc<count;kc++){int x=start+kc*(kw+gap),y=330+kr*76;draw_round_rect(fb,x,y,kw,58,9,(g_keyboard_row==kr&&g_keyboard_col==kc)?rgb(225,75,85):rgb(55,55,55));{char key[2]={g_keyboard_rows[kr][kc],0};text(fb,x+44,y+20,key,2,rgb(255,255,255));}}}
        {int widths[3]={190,230,190},x=TV_CARD_X0+250;for(kc=0;kc<3;kc++){draw_round_rect(fb,x,650,widths[kc],58,9,(g_keyboard_row==4&&g_keyboard_col==kc)?rgb(225,75,85):rgb(55,55,55));text(fb,x+18,672,actions[kc],2,rgb(255,255,255));x+=widths[kc]+24;}}
        text(fb,TV_CARD_X0,760,"D-PAD MOVE   CROSS TYPE   CIRCLE CLOSE",2,rgb(155,155,155));
    } else if(g_search_index==13) {
        const char *labels[4]={"SAFE-AREA MARGINS","PLAYBACK DEBUG HUD","DEFAULT VIDEO QUALITY","ABOUT / VERSION"};
        const char *values[3]={g_safe_area_enabled?"ON":"OFF",g_show_debug_hud?"ON":"OFF",g_default_quality==0?"AUTO":(g_default_quality==1?"1080P":"720P")};int k;
        text(fb,TV_CARD_X0,150,"SETTINGS",3,rgb(248,248,248));
        text(fb,TV_CARD_X0,205,"PERSONALIZE YOUR TV EXPERIENCE",2,rgb(150,150,150));
        for(k=0;k<4;k++){int y=270+k*112;if(k==g_setting_selected)draw_round_rect(fb,TV_CARD_X0,y-12,1412,84,12,rgb(54,54,54));text(fb,TV_CARD_X0+24,y+8,labels[k],2,rgb(245,245,245));text(fb,TV_CARD_X2+TV_CARD_WIDTH-280,y+8,k==3?"SMARTTUBE PS4 V2.9.1":values[k],2,rgb(210,210,210));}
        text(fb,TV_CARD_X0,760,"CROSS CHANGE   UP/DOWN SELECT   CIRCLE BACK",2,rgb(155,155,155));
        text(fb,TV_CARD_X0,802,"QUALITY IS A UI PREFERENCE; STREAM QUALITY WIRING IS NOT INCLUDED",1,rgb(125,125,125));
    } else if(g_video_count==0) {
        if(g_search_index>=8 && g_search_index<=12) {
            draw_cloud(fb,1110,400,rgb(125,125,125));
            text(fb,940,470,"NOTHING HERE YET",3,rgb(240,240,240));
            text(fb,890,530,"1. CHECK YOUR INTERNET CONNECTION",2,rgb(165,165,165));
            text(fb,890,568,"2. SIGN IN TO YOUR YOUTUBE ACCOUNT",2,rgb(165,165,165));
            text(fb,890,606,"3. TRY AGAIN LATER",2,rgb(165,165,165));
        } else {
            text(fb,920,400,"NO VIDEOS FOUND",3,rgb(245,245,245));
            text(fb,920,450,"TRY ANOTHER CATEGORY",2,rgb(160,160,160));
        }
    }
    fill(fb,TV_CARD_X0,1000,TV_CARD_X2+TV_CARD_WIDTH-TV_CARD_X0,1,rgb(55,55,55));
    text(fb,TV_CARD_X0,1018,"CROSS SELECT",1,rgb(165,165,165));
    text(fb,TV_CARD_X0+146,1018,"CIRCLE BACK",1,rgb(165,165,165));
    text(fb,TV_CARD_X0+286,1018,"TRIANGLE SEARCH",1,rgb(165,165,165));
    if(g_player_status[0]) text_clipped(fb,TV_CARD_X0+606,TV_FOOTER_Y,g_player_status,1,rgb(245,205,90),1760);
}
static void render_native_player(void) {
    uint32_t *fb=g_frames[g_frame_index]; char line[160];
    if(!g_show_debug_hud){fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(8,12,20));text(fb,100,100,"SMARTTUBE PLAYER",3,rgb(245,248,255));text(fb,100,190,player_view_status(&g_native_player),2,rgb(245,220,140));text(fb,100,970,"CROSS PAUSE/RESUME     CIRCLE BACK",2,rgb(220,230,245));return;}
    fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(8,12,20));
    fill(fb,0,0,SCREEN_W,8,rgb(35,120,220));
    text(fb,90,72,"SMARTTUBE NATIVE PLAYER TEST",3,rgb(245,248,255));
    fill(fb,90,150,1740,2,rgb(55,75,100));
    text(fb,100,210,"LIBSCEAVPLAYER MODULE STATUS",2,rgb(110,190,255));
    text(fb,100,285,player_view_status(&g_native_player),2,rgb(245,220,140));
    snprintf(line,sizeof(line),"MODULE ID: %u",g_native_player.module_id);
    text(fb,100,370,line,2,rgb(190,200,215));
    snprintf(line,sizeof(line),"PLAYER HANDLE: %016llX",(unsigned long long)g_native_player.handle);
    text(fb,100,425,line,2,rgb(190,200,215));
    snprintf(line,sizeof(line),"POSITION: %llu MS",(unsigned long long)player_view_current_time(&g_native_player));
    text(fb,100,480,line,2,rgb(190,200,215));
    snprintf(line,sizeof(line),"FILE OPEN: %u OK:%u RC:%d",g_native_player.file_open_calls,g_native_player.file_open_successes,g_native_player.file_open_last_return);
    text(fb,100,525,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"FILE CLOSE: %u RC:%d",g_native_player.file_close_calls,g_native_player.file_close_last_return);
    text(fb,100,555,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"SIZE CALLBACKS: %u LAST SIZE:%llu",g_native_player.file_size_calls,(unsigned long long)g_native_player.file_size_last_return);
    text(fb,100,585,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"READ CALLBACKS: %u RC:%d OFFSET:%llu WANT:%u",g_native_player.file_read_calls,g_native_player.file_read_last_return,(unsigned long long)g_native_player.file_read_last_offset,g_native_player.file_read_last_length);
    text(fb,100,615,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"ADD SOURCE RC:%d START RC:%s%d MODE:%s",g_native_player.add_source_error,g_native_player.start_called?"":"N/A ",g_native_player.start_called?g_native_player.start_error:0,g_native_player.direct_path_mode?"DIRECT /app0":"FILE CALLBACKS");
    text(fb,100,645,line,1,rgb(190,200,215));
    text(fb,100,675,"DECODED OUTPUT SUBMISSION DISABLED - DIAGNOSTIC PROBE ONLY",1,rgb(255,170,100));
    snprintf(line,sizeof(line),"VIDEO EX CALLS/FRAMES: %u / %u",g_native_player.video_ex_probe_calls,g_native_player.video_ex_probe_frames);
    text(fb,100,710,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"VIDEO CALLS/FRAMES: %u / %u SIZE:%ux%u",g_native_player.video_probe_calls,g_native_player.video_probe_frames,g_native_player.probe_width,g_native_player.probe_height);
    text(fb,100,740,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"VIDEO TS:%llu MS PITCH:%u PLANE CANDIDATE:%llu",(unsigned long long)g_native_player.probe_video_timestamp,g_native_player.probe_pitch,(unsigned long long)g_native_player.probe_video_plane_offset);
    text(fb,100,770,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"VIDEO BITS:LUMA %u CHROMA %u PDATA[0..15]:",g_native_player.probe_luma_bit_depth,g_native_player.probe_chroma_bit_depth);
    text(fb,100,800,line,1,rgb(190,200,215));
    {
        char bytes[96]; size_t used=0; uint32_t i;
        used+=(size_t)snprintf(bytes+used,sizeof(bytes)-used,"BYTES:");
        for(i=0;i<g_native_player.probe_video_bytes_count && used<sizeof(bytes);i++)
            used+=(size_t)snprintf(bytes+used,sizeof(bytes)-used," %02X",g_native_player.probe_video_bytes[i]);
        text(fb,100,830,bytes,1,rgb(190,200,215));
    }
    snprintf(line,sizeof(line),"AUDIO CALLS/FRAMES: %u / %u",g_native_player.audio_probe_calls,g_native_player.audio_probe_frames);
    text(fb,100,860,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"AUDIO CHANNELS:%u RATE:%u HZ SIZE:%u BYTES",g_native_player.probe_audio_channels,g_native_player.probe_audio_sample_rate,g_native_player.probe_audio_size);
    text(fb,100,890,line,1,rgb(190,200,215));
    fill(fb,90,920,1740,2,rgb(55,75,100));
    text(fb,100,970,"X PAUSE/RESUME",1,rgb(220,230,245));
    text(fb,520,970,"TRIANGLE SEARCH",1,rgb(220,230,245));
    text(fb,1120,970,"L1 R1 SEEK",1,rgb(220,230,245));
    text(fb,1500,970,"O BACK",1,rgb(220,230,245));
}

int main(int argc,char **argv) {
    int running=1, retry_pad=0;
    uint32_t prev=0;
    (void)argc; (void)argv;
    setvbuf(stdout,NULL,_IONBF,0);
    init_user();
    init_controller();
    if(init_video()!=0) { shutdown_controller(); shutdown_video(); return 1; }
    fetch_feed();
    while(running) {
        OrbisPadData d;
        uint32_t buttons=0, pressed, nav_pressed;
        memset(&d,0,sizeof(d));
        if(g_native_player.visible) {
            /* The diagnostic view owns a fresh controller poll every frame.
               Re-open immediately after a dropped handle so Back never strands
               the user on the player screen waiting for the grid's slow retry. */
            if(g_pad_handle<0) init_controller();
            if(g_pad_handle>=0 && scePadReadState(g_pad_handle,&d)==0 && d.connected) {
                buttons=d.buttons;
            } else {
                if(g_pad_handle>=0) { (void)scePadClose(g_pad_handle); g_pad_handle=-1; }
                prev=0;
            }
        } else {
            if(g_pad_handle>=0 && scePadReadState(g_pad_handle,&d)==0 && d.connected) {
                buttons=d.buttons;
                /* Left-stick navigation uses a conservative dead zone. */
                if(d.leftStick.x<64) buttons|=ORBIS_PAD_BUTTON_LEFT;
                if(d.leftStick.x>192) buttons|=ORBIS_PAD_BUTTON_RIGHT;
                if(d.leftStick.y<64) buttons|=ORBIS_PAD_BUTTON_UP;
                if(d.leftStick.y>192) buttons|=ORBIS_PAD_BUTTON_DOWN;
            } else if(g_pad_handle>=0) {
                (void)scePadClose(g_pad_handle);
                g_pad_handle=-1;
            }
        }
        if(!g_native_player.visible && g_pad_handle<0 && (++retry_pad%60)==0)
            init_controller();
        pressed=buttons&~prev;
        nav_pressed=navigation_events(buttons,prev);

        if(g_native_player.visible) {
            if(pressed&ORBIS_PAD_BUTTON_CIRCLE) player_view_stop(&g_native_player);
            else if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) player_view_stop(&g_native_player);
            else if(pressed&ORBIS_PAD_BUTTON_CROSS) (void)player_view_toggle_pause(&g_native_player);
            else if(pressed&ORBIS_PAD_BUTTON_L1) (void)player_view_seek(&g_native_player,-10000);
            else if(pressed&ORBIS_PAD_BUTTON_R1) (void)player_view_seek(&g_native_player,10000);
            if(g_native_player.visible) {
                player_view_poll_probe(&g_native_player);
                render_native_player();
                (void)sceVideoOutSubmitFlip(g_video_handle,g_frame_index,ORBIS_VIDEO_OUT_FLIP_VSYNC,g_flip_arg++);
                g_frame_index=(g_frame_index+1)%FRAME_BUFFER_COUNT;
                prev=buttons;
                sceKernelUsleep(FRAME_INTERVAL_US);                continue;
            }
        }

        if(pressed&ORBIS_PAD_BUTTON_OPTIONS) running=0;

        if(g_search_overlay) {
            if(nav_pressed&ORBIS_PAD_BUTTON_UP) search_move(0,-1);
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN) search_move(0,1);
            if(nav_pressed&ORBIS_PAD_BUTTON_LEFT) search_move(-1,0);
            if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT) search_move(1,0);
            if(pressed&ORBIS_PAD_BUTTON_CROSS) search_activate();
            if(pressed&ORBIS_PAD_BUTTON_CIRCLE) g_search_overlay=0;
        } else if(g_focus_sidebar) {
            if(nav_pressed&ORBIS_PAD_BUTTON_UP) {
                if(g_search_focus) g_search_focus=0;
                else if(g_sidebar_selected==0) g_search_focus=1;
                else g_sidebar_selected=(g_sidebar_selected+13)%14;
            }
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN) {
                if(g_search_focus) { g_search_focus=0; g_sidebar_selected=0; }
                else g_sidebar_selected=(g_sidebar_selected+1)%14;
            }
            if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT) g_focus_sidebar=0;
            if(pressed&ORBIS_PAD_BUTTON_CROSS) {
                if(g_search_focus) open_search_dialog();
                else {
                    g_search_index=g_sidebar_selected;
                    g_custom_search[0]='\0';
                    g_focus_sidebar=0;
                    if(g_search_index==13){g_video_count=0;g_selected=g_scroll=0;}
                    else fetch_feed();
                }
            }
        } else if(!g_search_overlay && g_search_index==13) {
            if(nav_pressed&ORBIS_PAD_BUTTON_UP) g_setting_selected=(g_setting_selected+3)%4;
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN) g_setting_selected=(g_setting_selected+1)%4;
            if(pressed&ORBIS_PAD_BUTTON_CROSS) {
                if(g_setting_selected==0)g_safe_area_enabled=!g_safe_area_enabled;
                else if(g_setting_selected==1)g_show_debug_hud=!g_show_debug_hud;
                else if(g_setting_selected==2)g_default_quality=(g_default_quality+1)%3;
            }
        } else if(!g_search_overlay) {
            if((nav_pressed&ORBIS_PAD_BUTTON_LEFT) && g_selected%3==0) {
                g_focus_sidebar=1;
                g_sidebar_selected=0;
                g_search_focus=0;
            } else if(nav_pressed&ORBIS_PAD_BUTTON_LEFT && g_selected>0) --g_selected;
            if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT && g_selected%3<2 && g_selected+1<g_video_count) ++g_selected;
            if(nav_pressed&ORBIS_PAD_BUTTON_UP && g_selected>=3) g_selected-=3;
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN && g_selected+3<g_video_count) g_selected+=3;
            if(pressed&ORBIS_PAD_BUTTON_CROSS && g_video_count>0)
                (void)launch_selected_video();
            if(pressed&ORBIS_PAD_BUTTON_SQUARE) {
                /* Square is a direct test shortcut; Cross uses the selected card
                   but both exercise the same packaged MP4 source. */
                (void)player_view_start(&g_native_player,"/app0/assets/test.mp4");
            }
        }

        if(pressed&ORBIS_PAD_BUTTON_CIRCLE) {
            g_focus_sidebar=1;
            g_search_focus=0;
        }
        if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) {
            if(g_search_overlay)g_search_overlay=0;else open_search_dialog();
            g_focus_sidebar=0;
            g_search_focus=0;
        }
        if(!g_search_overlay && g_search_index!=13 && (pressed&ORBIS_PAD_BUTTON_L1)) {
            g_custom_search[0]='\0';
            g_search_index=(g_search_index+13)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
            fetch_feed();
        }
        if(!g_search_overlay && g_search_index!=13 && (pressed&ORBIS_PAD_BUTTON_R1)) {
            g_custom_search[0]='\0';
            g_search_index=(g_search_index+1)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
            fetch_feed();
        }
        thumbnail_queue_visible();
        g_scroll=(g_selected/6)*6;
        render();
        (void)sceVideoOutSubmitFlip(g_video_handle,g_frame_index,ORBIS_VIDEO_OUT_FLIP_VSYNC,g_flip_arg++);
        g_frame_index=(g_frame_index+1)%FRAME_BUFFER_COUNT;
        prev=buttons;
        sceKernelUsleep(FRAME_INTERVAL_US);
    }
    player_view_stop(&g_native_player);
    shutdown_controller();
    thumbnail_worker_stop();
    smarttube_http_transport_shutdown();
    shutdown_video();
    return 0;
}