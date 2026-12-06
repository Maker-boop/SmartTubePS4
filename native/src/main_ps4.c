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
 char views[INNERTUBE_STAT_CAP]; char duration[INNERTUBE_DURATION_CAP];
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
static int g_search_focus;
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
/* Resolver work runs on the existing background worker so SceHttp does not
   block controller navigation. All fields below are protected by g_thumb_mutex. */
static int g_player_resolve_pending, g_player_resolve_done;
static char g_player_resolve_video_id[INNERTUBE_ID_CAP];
static char g_player_resolve_url[INNERTUBE_STREAM_URL_CAP];
static char g_player_resolve_message[STATUS_CAPACITY];
/* Screen 0 is a real search: browseId FEtrending is a hard 400 on ANDROID_VR. */
static const char *g_searches[] = {
    "trending videos", "YouTube Shorts", "kids videos", "sports highlights",
    "live streams", "gaming videos", "latest news", "music videos",
    "YouTube channels", "subscription videos"
};
static const char *g_nav_labels[] = {
    "HOME", "SHORTS", "KIDS", "SPORTS", "LIVE",
    "GAMING", "NEWS", "MUSIC", "CHANNELS", "SUBSCRIPTIONS"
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
#define THUMBNAIL_VISIBLE_COUNT 8

static void draw_thumbnail_scaled(uint32_t *fb,int x,int y,int w,int h,
                                  const uint8_t *rgba,int src_w,int src_h) {
    int dx,dy;
    if(!rgba || src_w<=0 || src_h<=0) return;
    for(dy=0;dy<h;dy++) {
        int sy=(dy*src_h)/h;
        for(dx=0;dx<w;dx++) {
            int sx=(dx*src_w)/w;
            const uint8_t *p=rgba+((size_t)sy*(size_t)src_w+(size_t)sx)*4u;
            if(x+dx>=0 && y+dy>=0 && x+dx<SCREEN_W && y+dy<SCREEN_H)
                fb[(size_t)(y+dy)*SCREEN_W+(size_t)(x+dx)]=OPAQUE|((uint32_t)p[0]<<16)|
                    ((uint32_t)p[1]<<8)|(uint32_t)p[2];
        }
    }
}
static void fetch_feed(void);
static void render(void);


static int resolve_youtube_stream(const char *video_id,char *url,size_t url_cap,
                                  char *message,size_t message_cap) {
    char request_body[512];
    char *response;
    size_t response_size=0;
    int32_t request_len,http_status=0;
    innertube_stream_t stream;
    int32_t rc;
    const size_t response_cap=1024u*1024u;
    if(!url || url_cap==0 || !message || message_cap==0) return -1;
    url[0]='\0'; message[0]='\0';
    request_len=innertube_build_player_body(video_id,request_body,sizeof(request_body));
    if(request_len<=0) {
        snprintf(message,message_cap,"INVALID YOUTUBE VIDEO ID");
        return -1;
    }
    response=(char *)malloc(response_cap);
    if(!response) {
        snprintf(message,message_cap,"PLAYER RESPONSE OUT OF MEMORY");
        return -1;
    }
    rc=smarttube_innertube_player_post(request_body,(size_t)request_len,
                                        response,response_cap,&response_size,&http_status);
    if(rc<0) {
        snprintf(message,message_cap,"INNERTUBE HTTP %d RC %d",http_status,rc);
        free(response);
        return rc;
    }
    rc=innertube_parse_player_response(response,response_size,&stream);
    free(response);
    if(rc==-2) {
        snprintf(message,message_cap,"VIDEO NOT PLAYABLE / LOGIN OR AGE GATE");
        return rc;
    }
    if(rc<0) {
        snprintf(message,message_cap,"NO DIRECT MUXED H264/AAC MP4 FORMAT");
        return rc;
    }
    if(strlen(stream.url)>=url_cap) {
        snprintf(message,message_cap,"RESOLVED STREAM URL TOO LONG");
        return -1;
    }
    snprintf(url,url_cap,"%s",stream.url);
    if(stream.height)
        snprintf(message,message_cap,"RESOLVED %up H264/AAC MP4",stream.height);
    else
        snprintf(message,message_cap,"RESOLVED H264/AAC MP4");
    return 0;
}

static void *thumbnail_worker_main(void *unused) {
    (void)unused;
    for(;;) {
        thumbnail_job_t job;
        int have_job,do_resolve=0;
        char resolve_id[INNERTUBE_ID_CAP];
        uint8_t *encoded=NULL, *decoded=NULL;
        size_t encoded_size=0;
        int width=0,height=0,i;
        resolve_id[0]='\0';
        scePthreadMutexLock(&g_thumb_mutex);
        if(!g_thumb_running) { scePthreadMutexUnlock(&g_thumb_mutex); break; }
        if(g_player_resolve_pending) {
            snprintf(resolve_id,sizeof(resolve_id),"%s",g_player_resolve_video_id);
            g_player_resolve_pending=0;
            do_resolve=1;
        }
        have_job=do_resolve?0:thumbnail_queue_pop(&g_thumb_queue,&job);
        scePthreadMutexUnlock(&g_thumb_mutex);

        if(do_resolve) {
            char url[INNERTUBE_STREAM_URL_CAP];
            char message[STATUS_CAPACITY];
            int rc=resolve_youtube_stream(resolve_id,url,sizeof(url),message,sizeof(message));
            scePthreadMutexLock(&g_thumb_mutex);
            if(rc==0) snprintf(g_player_resolve_url,sizeof(g_player_resolve_url),"%s",url);
            else g_player_resolve_url[0]='\0';
            snprintf(g_player_resolve_message,sizeof(g_player_resolve_message),"%s",message);
            g_player_resolve_done=1;
            scePthreadMutexUnlock(&g_thumb_mutex);
            continue;
        }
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
static void open_search_dialog(void) {
    wchar_t input[128]; SmartTubeImeDialogSetting setting; SmartTubeImeDialogResult result;
    SmartTubeImeDialogStatus status; char query[128]; size_t used=0; int i;
    memset(input,0,sizeof(input)); memset(&setting,0,sizeof(setting)); memset(&result,0,sizeof(result));
    setting.userId=(uint32_t)g_user_id; setting.type=SMARTTUBE_IME_TYPE_DEFAULT;
    setting.enterLabel=SMARTTUBE_IME_BUTTON_SEARCH; setting.inputMethod=SMARTTUBE_IME_INPUT_DEFAULT;
    setting.maxTextLength=127; setting.inputTextBuffer=input;
    setting.horizontalAlignment=SMARTTUBE_IME_ALIGN_HCENTER; setting.verticalAlignment=SMARTTUBE_IME_ALIGN_CENTER;
    setting.placeholder=L"Search YouTube"; setting.title=L"Search YouTube";
    if(sceImeDialogInit(&setting,NULL)<0) { snprintf(g_status,sizeof(g_status),"SEARCH KEYBOARD FAILED TO OPEN"); return; }
    do { status=sceImeDialogGetStatus(); if(status==SMARTTUBE_IME_STATUS_RUNNING) (void)sceKernelUsleep(16000); }
    while(status==SMARTTUBE_IME_STATUS_RUNNING);
    if(sceImeDialogGetResult(&result)==0 && result.endstatus==SMARTTUBE_DIALOG_OK) {
        for(i=0;input[i] && i<127;i++) {
            uint32_t cp=(uint32_t)input[i];
            if(cp<0x20) continue;
            if(!append_utf8(query,sizeof(query),&used,cp)) break;
        }
        if(used>0) {
            snprintf(g_custom_search,sizeof(g_custom_search),"%s",query);
            g_search_index=0;
            fetch_feed();
            g_focus_sidebar=0;
            g_search_focus=0;
        }
    }
    (void)sceImeDialogTerm();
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
    snprintf(v->duration,sizeof(v->duration),"%s",item->duration);
    snprintf(v->thumbnail_url,sizeof(v->thumbnail_url),"%s",item->thumbnail_url);
    return 1;
}
/* Local test-media playback is retired. The next milestone resolves the
   selected YouTube video ID to an authorized playable stream URL. */
static int launch_selected_video(void) {
    if(g_selected<0 || g_selected>=g_video_count) {
        snprintf(g_player_status,sizeof(g_player_status),"NO VIDEO SELECTED");
        return -1;
    }
    if(thumbnail_worker_start()!=0) {
        snprintf(g_player_status,sizeof(g_player_status),"RESOLVER WORKER FAILED TO START");
        return -1;
    }
    scePthreadMutexLock(&g_thumb_mutex);
    if(g_player_resolve_pending || g_player_resolve_done) {
        scePthreadMutexUnlock(&g_thumb_mutex);
        snprintf(g_player_status,sizeof(g_player_status),"YOUTUBE STREAM RESOLUTION ALREADY RUNNING");
        return -1;
    }
    snprintf(g_player_resolve_video_id,sizeof(g_player_resolve_video_id),"%s",g_videos[g_selected].id);
    g_player_resolve_url[0]='\0';
    g_player_resolve_message[0]='\0';
    g_player_resolve_pending=1;
    scePthreadMutexUnlock(&g_thumb_mutex);
    snprintf(g_player_status,sizeof(g_player_status),"RESOLVING YOUTUBE H264/AAC STREAM...");
    return 0;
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
static void draw_wrapped_clipped(uint32_t *fb,int x,int y,const char *s,
                                 int max_chars,int max_lines,int scale,
                                 uint32_t color,int clip_right) {
    int line=0;
    const char *p=s;
    while(*p && line<max_lines) {
        char chunk[64];
        int n=0;
        while(p[n] && n<max_chars && n<(int)sizeof(chunk)-1) ++n;
        if(n==0) break;
        if(p[n] && n==max_chars) {
            int cut=n;
            while(cut>0 && p[cut]!=' ' && p[cut-1]!=' ') --cut;
            if(cut>0) n=cut;
        }
        memcpy(chunk,p,(size_t)n);
        chunk[n]='\0';
        text_clipped(fb,x,y+line*24,chunk,scale,color,clip_right);
        p+=n;
        while(*p==' ') ++p;
        ++line;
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
    }
}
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
        default: fill(fb,x+2,y+3,20,17,color); fill(fb,x+5,y+7,14,2,rgb(211,47,47)); fill(fb,x+5,y+12,14,2,rgb(211,47,47)); break;
    }
}
static void render(void) {
    uint32_t *fb=g_frames[g_frame_index];
    int row,col,first;
    const int sidebar_w=280, card_w=360, card_h=302, thumb_w=336, thumb_h=189;
    if(!fb)return;
    fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(24,24,24));
    /* SmartTube red navigation rail. */
    fill(fb,0,0,sidebar_w,SCREEN_H,rgb(211,47,47));
    fill(fb,0,0,sidebar_w,7,rgb(198,40,40));
    /* Keep Search below the PS4 top-left system overlay, with Home directly beneath. */
    draw_circle(fb,42,82,25,(g_focus_sidebar && g_search_focus)?rgb(155,24,24):rgb(198,40,40));
    /* Search glyph in the circular button. */
    draw_circle(fb,39,79,9,rgb(255,255,255));
    draw_circle(fb,39,79,5,rgb(198,40,40));
    fill(fb,46,86,12,3,rgb(255,255,255));
    draw_circle(fb,235,82,22,rgb(176,35,35));
    text(fb,228,75,"U",2,rgb(255,255,255));
    text(fb,82,75,"SEARCH",2,rgb(255,255,255));
    fill(fb,18,124,244,1,rgb(230,95,95));
    for(col=0;col<10;col++) {
        int y=144+col*78;
        uint32_t fg=(col==g_sidebar_selected)?rgb(255,255,255):rgb(255,224,224);
        if(g_focus_sidebar && !g_search_focus && col==g_sidebar_selected) {
            fill(fb,12,y,256,58,rgb(178,35,35));
            fill(fb,12,y,4,58,rgb(255,255,255));
        } else if(col==g_sidebar_selected) {
            fill(fb,12,y,256,58,rgb(198,40,40));
        }
        draw_nav_icon(fb,30,y+17,col,fg);
        text(fb,72,y+22,g_nav_labels[col],2,fg);
    }
    /* Header is deliberately aligned to the right; keep the upper-left clean. */
    {
        time_t now=time(NULL);
        struct tm *tmv=localtime(&now);
        char clock_text[32]="--:--";
        char date_text[40]="";
        if(tmv) {
            (void)strftime(clock_text,sizeof(clock_text),"%I:%M %p",tmv);
            (void)strftime(date_text,sizeof(date_text),"%a, %b %d",tmv);
        }
        text(fb,1510,38,date_text,1,rgb(190,190,190));
        text(fb,1510,58,clock_text,2,rgb(245,245,245));
        draw_circle(fb,1818,55,27,rgb(211,47,47));
        text(fb,1807,41,"S",4,rgb(255,255,255));
    }
    /* Shelf one: recommendations. Four cards fit across the 16:9 canvas. */
    text(fb,316,128,"RECOMMENDED",3,rgb(245,245,245));
    text(fb,316,165,"PICK UP WHERE YOU LEFT OFF",1,rgb(150,150,150));
    first=(g_selected/8)*8;
    for(row=0;row<2;row++) {
        if(row==1) {
            text(fb,316,540,"RECENTLY UPLOADED",2,rgb(245,245,245));
            text(fb,316,568,"MORE FROM THIS CATEGORY",1,rgb(150,150,150));
        }
        for(col=0;col<4;col++) {
            int slot=row*4+col, idx=first+slot;
            int x=316+col*390, y=(row==0)?202:610;
            int selected=(idx==g_selected && !g_focus_sidebar);
            uint32_t edge=selected?rgb(255,255,255):rgb(48,48,48);
            int t;
            if(idx>=g_video_count) continue;
            fill(fb,x,y,card_w,card_h,rgb(31,31,31));
            fill(fb,x,y,card_w,selected?4:1,edge);
            fill(fb,x,y+card_h-(selected?4:1),card_w,selected?4:1,edge);
            fill(fb,x,y,selected?4:1,card_h,edge);
            fill(fb,x+card_w-(selected?4:1),y,selected?4:1,card_h,edge);
            {
                const uint8_t *thumb=NULL; int tw=0,th=0;
                if(g_thumb_mutex_ready) scePthreadMutexLock(&g_thumb_mutex);
                thumb=g_videos[idx].thumb_pixels;
                tw=g_videos[idx].thumb_w; th=g_videos[idx].thumb_h;
                if(g_thumb_mutex_ready) scePthreadMutexUnlock(&g_thumb_mutex);
                if(thumb) draw_thumbnail_scaled(fb,x+12,y+12,thumb_w,thumb_h,thumb,tw,th);
                else {
                    fill(fb,x+12,y+12,thumb_w,thumb_h,rgb(42,42,42));
                    fill(fb,x+12,y+12,thumb_w,2,rgb(65,65,65));
                    fill(fb,x+12,y+12+thumb_h-2,thumb_w,2,rgb(65,65,65));
                    fill(fb,x+12,y+12,2,thumb_h,rgb(65,65,65));
                    fill(fb,x+12+thumb_w-2,y+12,2,thumb_h,rgb(65,65,65));
                    draw_play_mark(fb,x+180,y+106,rgb(211,47,47));
                }
            }
            if(g_videos[idx].duration[0]) {
                int len=(int)strlen(g_videos[idx].duration);
                int bw=len*6+18;
                fill(fb,x+12+thumb_w-bw-5,y+12+thumb_h-27,bw,21,rgb(12,12,12));
                text(fb,x+12+thumb_w-bw+3,y+12+thumb_h-21,g_videos[idx].duration,1,rgb(255,255,255));
            }
            draw_wrapped_clipped(fb,x+12,y+210,g_videos[idx].title,28,2,2,
                                  selected?rgb(255,255,255):rgb(235,235,235),
                                  x+card_w-12);
            if(g_videos[idx].channel[0]) {
                char meta[96];
                if(g_videos[idx].views[0])
                    snprintf(meta,sizeof(meta),"%s  ·  %s",g_videos[idx].channel,g_videos[idx].views);
                else snprintf(meta,sizeof(meta),"%s",g_videos[idx].channel);
                text(fb,x+12,y+270,meta,1,rgb(160,160,160));
            }
            /* A subtle selected underline reinforces focus without changing card geometry. */
            if(selected) for(t=0;t<card_w;t++) pixel(fb,x+t,y+card_h-1,rgb(255,255,255));
        }
    }
    if(g_video_count==0) {
        text(fb,340,270,"NO VIDEOS FOUND",3,rgb(245,245,245));
        text(fb,342,322,"TRY ANOTHER CATEGORY",2,rgb(160,160,160));
        if(g_status[0]) draw_wrapped(fb,342,374,g_status,70,1,1,rgb(145,145,145));
    }
    fill(fb,304,1000,1580,1,rgb(55,55,55));
    text(fb,316,1022,"DPAD  BROWSE",1,rgb(165,165,165));
    text(fb,500,1022,"X  SELECT",1,rgb(165,165,165));
    text(fb,650,1022,"O  BACK",1,rgb(165,165,165));
    text(fb,800,1022,"TRIANGLE  SEARCH",1,rgb(165,165,165));
    if(g_player_status[0])
        text_clipped(fb,1010,1022,g_player_status,1,rgb(245,205,90),1760);
    {
        char page[24];
        snprintf(page,sizeof(page),"%d / %d",g_video_count?g_selected+1:0,g_video_count);
        text(fb,1780,1022,page,1,rgb(165,165,165));
    }
}

static void render_native_player(void) {
    uint32_t *fb=g_frames[g_frame_index]; char line[160];
    fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(8,12,20));
    fill(fb,0,0,SCREEN_W,8,rgb(35,120,220));
    text(fb,90,72,"SMARTTUBE NATIVE PLAYER DIAGNOSTICS",3,rgb(245,248,255));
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
    text(fb,100,675,"VIDEO/AUDIO OUTPUT NOT WIRED - DIAGNOSTIC ONLY",1,rgb(255,170,100));
    snprintf(line,sizeof(line),"EVENTS:%u READY:%u LAST:%d SRC:%d PAYLOAD:%016llX",
        __atomic_load_n(&g_native_player.event_count,__ATOMIC_ACQUIRE),
        __atomic_load_n(&g_native_player.ready_event_count,__ATOMIC_ACQUIRE),
        __atomic_load_n(&g_native_player.last_event_id,__ATOMIC_ACQUIRE),
        __atomic_load_n(&g_native_player.last_event_source_id,__ATOMIC_ACQUIRE),
        (unsigned long long)__atomic_load_n(&g_native_player.last_event_payload_address,__ATOMIC_ACQUIRE));
    text(fb,100,930,line,1,rgb(190,200,215));
    {
        uint32_t head=__atomic_load_n(&g_native_player.event_log_sequence,__ATOMIC_ACQUIRE);
        uint32_t first=head>5u?head-5u:1u, seq, row=0;
        for(seq=first;seq<=head && row<6u;seq++,row++) {
            player_event_record_t *e=&g_native_player.event_log[(seq-1u)%PLAYER_EVENT_LOG_CAPACITY];
            uint32_t seen=__atomic_load_n(&e->sequence,__ATOMIC_ACQUIRE);
            if(seen==seq) {
                snprintf(line,sizeof(line),"EVT #%u ID:%d SRC:%d DATA:%016llX",
                    seq,__atomic_load_n(&e->event_id,__ATOMIC_RELAXED),
                    __atomic_load_n(&e->source_id,__ATOMIC_RELAXED),
                    (unsigned long long)__atomic_load_n(&e->payload_address,__ATOMIC_RELAXED));
                text(fb,930,370+(int)row*34,line,1,rgb(190,200,215));
            }
        }
    }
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
    text(fb,520,970,"TRIANGLE RETRY AFTER READY",1,rgb(220,230,245));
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

        /* Consume a completed background player lookup on the UI thread. */
        if(!g_native_player.visible && g_thumb_mutex_ready) {
            char resolved_url[INNERTUBE_STREAM_URL_CAP];
            char resolve_message[STATUS_CAPACITY];
            int completed=0;
            resolved_url[0]='\0'; resolve_message[0]='\0';
            scePthreadMutexLock(&g_thumb_mutex);
            if(g_player_resolve_done) {
                snprintf(resolved_url,sizeof(resolved_url),"%s",g_player_resolve_url);
                snprintf(resolve_message,sizeof(resolve_message),"%s",g_player_resolve_message);
                g_player_resolve_done=0;
                completed=1;
            }
            scePthreadMutexUnlock(&g_thumb_mutex);
            if(completed) {
                snprintf(g_player_status,sizeof(g_player_status),"%s",resolve_message);
                if(resolved_url[0]) {
                    int start_rc=player_view_start(&g_native_player,resolved_url);
                    if(start_rc==0) snprintf(g_player_status,sizeof(g_player_status),"STREAM ADDED - WAITING FOR DECODED OUTPUT");
                    else if(g_native_player.visible) snprintf(g_player_status,sizeof(g_player_status),"%s",player_view_status(&g_native_player));
                }
            }
        }


        if(g_native_player.visible) {
            if(pressed&ORBIS_PAD_BUTTON_CIRCLE) player_view_stop(&g_native_player);
            else if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) {
                (void)player_view_start_if_ready(&g_native_player);
            }
            else if(pressed&ORBIS_PAD_BUTTON_CROSS) (void)player_view_toggle_pause(&g_native_player);
            else if(pressed&ORBIS_PAD_BUTTON_L1) (void)player_view_seek(&g_native_player,-10000);
            else if(pressed&ORBIS_PAD_BUTTON_R1) (void)player_view_seek(&g_native_player,10000);
            if(g_native_player.visible) {
                player_view_poll_probe(&g_native_player);
                render_native_player();
                (void)sceVideoOutSubmitFlip(g_video_handle,g_frame_index,ORBIS_VIDEO_OUT_FLIP_VSYNC,g_flip_arg++);
                g_frame_index=(g_frame_index+1)%FRAME_BUFFER_COUNT;
                prev=buttons;
                sceKernelUsleep(FRAME_INTERVAL_US);
                continue;
            }
        }

        if(pressed&ORBIS_PAD_BUTTON_OPTIONS) running=0;

        if(g_focus_sidebar) {
            if(nav_pressed&ORBIS_PAD_BUTTON_UP) {
                if(g_search_focus) g_search_focus=0;
                else if(g_sidebar_selected==0) g_search_focus=1;
                else g_sidebar_selected=(g_sidebar_selected+9)%10;
            }
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN) {
                if(g_search_focus) { g_search_focus=0; g_sidebar_selected=0; }
                else g_sidebar_selected=(g_sidebar_selected+1)%10;
            }
            if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT) g_focus_sidebar=0;
            if(pressed&ORBIS_PAD_BUTTON_CROSS) {
                if(g_search_focus) open_search_dialog();
                else {
                    g_search_index=g_sidebar_selected;
                    g_custom_search[0]='\0';
                    fetch_feed();
                    g_focus_sidebar=0;
                }
            }
        } else {
            if((nav_pressed&ORBIS_PAD_BUTTON_LEFT) && g_selected%4==0) {
                g_focus_sidebar=1;
                g_sidebar_selected=0;
                g_search_focus=0;
            } else if(nav_pressed&ORBIS_PAD_BUTTON_LEFT && g_selected>0) --g_selected;
            if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT && g_selected%4<3 && g_selected+1<g_video_count) ++g_selected;
            if(nav_pressed&ORBIS_PAD_BUTTON_UP && g_selected>=4) g_selected-=4;
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN && g_selected+4<g_video_count) g_selected+=4;
            if(pressed&ORBIS_PAD_BUTTON_CROSS)
                (void)launch_selected_video();
            if(pressed&ORBIS_PAD_BUTTON_SQUARE) {
                snprintf(g_player_status,sizeof(g_player_status),
                         "CROSS RESOLVES AND PLAYS THE SELECTED VIDEO");
            }
        }

        if(pressed&ORBIS_PAD_BUTTON_CIRCLE) {
            g_focus_sidebar=0;
            g_search_focus=0;
            g_sidebar_selected=0;
        }
        if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) {
            open_search_dialog();
            g_focus_sidebar=0;
            g_search_focus=0;
        }
        if(pressed&ORBIS_PAD_BUTTON_L1) {
            g_custom_search[0]='\0';
            g_search_index=(g_search_index+9)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
            fetch_feed();
        }
        if(pressed&ORBIS_PAD_BUTTON_R1) {
            g_custom_search[0]='\0';
            g_search_index=(g_search_index+1)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
            fetch_feed();
        }
        thumbnail_queue_visible();
        g_scroll=(g_selected/8)*8;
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
