/* SmartTubePS4 native UI and feed client. */
#include <sys/types.h>
#include <sys/stat.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <time.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/Rtc.h>
#include <orbis/libkernel.h>
#include "ps4_ime_dialog.h"

#include "feed.h"
#include "ps4_http_transport.h"
#include "thumbnail_decode.h"
#include "thumbnail_queue.h"
#include "player_view.h"
#include "youtube_stream.h"
#include "font_renderer.h"
#include "release_metadata.h"
#include "app_version.h"
#include "google_oauth.h"
#include "youtube_profile.h"
#include "boot_log.h"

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
#define TV_SIDEBAR_ROW_START 250
#define TV_SIDEBAR_ROW_STEP 54
#define TV_SIDEBAR_ROW_HEIGHT 50
#define TV_FOOTER_Y 982
#if (TV_CARD_X2 + TV_CARD_WIDTH) > (SCREEN_W - TV_SAFE_HORIZONTAL)
#error "TV cards exceed the horizontal overscan safe area"
#endif
#if (TV_SIDEBAR_ROW_START + 13 * TV_SIDEBAR_ROW_STEP + TV_SIDEBAR_ROW_HEIGHT) > (SCREEN_H - TV_SAFE_VERTICAL)
#error "Sidebar rows exceed the vertical overscan safe area"
#endif
#if (TV_FOOTER_Y + 54) > (SCREEN_H - TV_SAFE_VERTICAL)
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
 char id[32]; char title[TITLE_CAPACITY]; char title_lines[2][TITLE_CAPACITY]; char channel[INNERTUBE_CHANNEL_CAP];
 char views[INNERTUBE_STAT_CAP]; char views_compact[64]; char published_time[INNERTUBE_STAT_CAP]; char published_compact[48]; char duration[INNERTUBE_DURATION_CAP];
 char thumbnail_url[INNERTUBE_THUMBNAIL_CAP];
 uint8_t *thumb_pixels; int thumb_w, thumb_h;
 uint32_t *thumb_texture;
 uint32_t *hero_texture;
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
static OrbisPthreadMutex g_network_mutex;
static int g_network_mutex_ready;
static int g_profile_started;
static FILE *g_startup_log;

/* Startup diagnostics contain stage names and return codes only; never tokens. */
static void startup_diag_open(void) {
    (void)mkdir("/data/SmartTubePS4", 0700);
    g_startup_log = fopen("/data/SmartTubePS4/startup.log", "wb");
    if (g_startup_log) {
        (void)chmod("/data/SmartTubePS4/startup.log", 0600);
        fputs("SmartTubePS4 startup diagnostics\n", g_startup_log);
        fflush(g_startup_log);
    }
}
static void startup_diag(const char *stage, int32_t rc) {
    if (g_startup_log) {
        fprintf(g_startup_log, "%s rc=%ld\n", stage ? stage : "UNKNOWN", (long)rc);
        fflush(g_startup_log);
    }
}
static void startup_diag_close(void) {
    if (g_startup_log) { fclose(g_startup_log); g_startup_log = NULL; }
}

void smarttube_network_lock(void) { if(g_network_mutex_ready) (void)scePthreadMutexLock(&g_network_mutex); }
void smarttube_network_unlock(void) { if(g_network_mutex_ready) (void)scePthreadMutexUnlock(&g_network_mutex); }
static OrbisPthread g_update_thread;
static int g_update_thread_started, g_update_checking, g_update_download_ready;
static char g_update_value[64] = "PRESS X TO CHECK";
static st_release_metadata_t g_update_release;
static int g_thumb_page=-1;
static int g_pad_initialized;
static char g_status[STATUS_CAPACITY] = "STARTING";
static char g_player_status[STATUS_CAPACITY] = "";
static player_view_t g_native_player;
static player_view_t g_native_audio_player;
static OrbisPthread g_playback_thread;
static int g_playback_busy;
static int g_playback_thread_started;
static char g_playback_video_id[32];
static int g_playback_quality;
static int g_player_status_lock;
static void player_status_lock(void) {
    while(__atomic_exchange_n(&g_player_status_lock,1,__ATOMIC_ACQUIRE))
        sceKernelUsleep(100);
}
static void player_status_unlock(void) {
    __atomic_store_n(&g_player_status_lock,0,__ATOMIC_RELEASE);
}
static void player_status_setf(const char *format,...) {
    va_list args;
    player_status_lock();
    va_start(args,format);
    vsnprintf(g_player_status,sizeof(g_player_status),format,args);
    va_end(args);
    player_status_unlock();
}
static void player_status_copy(char *out,size_t capacity) {
    if(!out||capacity==0)return;
    player_status_lock();
    snprintf(out,capacity,"%s",g_player_status);
    player_status_unlock();
}
static int playback_busy_load(void) {
    return __atomic_load_n(&g_playback_busy,__ATOMIC_ACQUIRE);
}
static void playback_busy_store(int value) {
    __atomic_store_n(&g_playback_busy,value,__ATOMIC_RELEASE);
}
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
                int corner=16, cx=dx, cy=dy, outside=0;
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

typedef struct update_file_sink {
    FILE *file;
    uint8_t prefix[4];
    size_t prefix_size;
    int header_valid;
    int committed;
} update_file_sink_t;

#define UPDATE_TEMP_PATH "/data/SmartTubePS4/update.pkg.part"
#define UPDATE_FINAL_PATH "/data/SmartTubePS4/update.pkg"

static int update_file_write(void *context,const uint8_t *data,size_t size) {
    static const uint8_t pkg_magic[4]={0x7f,0x43,0x4e,0x54};
    update_file_sink_t *sink=(update_file_sink_t *)context;
    if(!sink||!sink->file||(!data&&size)) return -1;
    if(!sink->header_valid) {
        size_t need=sizeof(sink->prefix)-sink->prefix_size;
        size_t take=size<need?size:need;
        if(take) {
            memcpy(sink->prefix+sink->prefix_size,data,take);
            sink->prefix_size+=take;
            data+=take;
            size-=take;
        }
        if(sink->prefix_size<sizeof(sink->prefix)) return 0;
        if(memcmp(sink->prefix,pkg_magic,sizeof(pkg_magic))!=0) return -1;
        if(fwrite(sink->prefix,1,sizeof(sink->prefix),sink->file)!=sizeof(sink->prefix))
            return -1;
        sink->header_valid=1;
    }
    return size&&fwrite(data,1,size,sink->file)!=size?-1:0;
}
static int update_file_commit(void *context) {
    update_file_sink_t *sink=(update_file_sink_t *)context;
    if(!sink||!sink->file||!sink->header_valid) return -1;
    if(fflush(sink->file)!=0) return -1;
    if(fclose(sink->file)!=0) { sink->file=NULL; return -1; }
    sink->file=NULL;
    if(rename(UPDATE_TEMP_PATH,UPDATE_FINAL_PATH)!=0) return -1;
    sink->committed=1;
    return 0;
}
static void update_file_abort(void *context) {
    update_file_sink_t *sink=(update_file_sink_t *)context;
    if(!sink) return;
    if(sink->file) { (void)fclose(sink->file); sink->file=NULL; }
    if(!sink->committed) (void)remove(UPDATE_TEMP_PATH);
}
static void update_download_progress(void *context,uint64_t received,uint64_t expected) {
    unsigned percent;
    (void)context;
    if(expected==0) return;
    percent=(unsigned)((received*100u)/expected);
    scePthreadMutexLock(&g_thumb_mutex);
    snprintf(g_update_value,sizeof(g_update_value),"DOWNLOADING %u%%",percent);
    scePthreadMutexUnlock(&g_thumb_mutex);
}
static void *update_download_worker(void *unused) {
    st_release_metadata_t release;
    update_file_sink_t file_sink;
    st_update_sink_t sink;
    int32_t rc;
    char failure_stage[24] = "START";
    (void)unused;
    scePthreadMutexLock(&g_thumb_mutex);
    release=g_update_release;
    scePthreadMutexUnlock(&g_thumb_mutex);
    memset(&file_sink,0,sizeof(file_sink));
    (void)mkdir("/data/SmartTubePS4",0700);
    file_sink.file=fopen(UPDATE_TEMP_PATH,"wb");
    if(!file_sink.file) {
        scePthreadMutexLock(&g_thumb_mutex);
        snprintf(g_update_value,sizeof(g_update_value),"SAVE PATH ERROR");
        g_update_checking=0;
        scePthreadMutexUnlock(&g_thumb_mutex);
        return NULL;
    }
    sink.write=update_file_write;
    sink.commit=update_file_commit;
    sink.abort=update_file_abort;
    sink.context=&file_sink;
    scePthreadMutexLock(&g_network_mutex);
    rc=smarttube_release_asset_http_download(release.download_url,
            release.asset_size,release.sha256,&sink,
            update_download_progress,NULL,failure_stage,sizeof(failure_stage));
    scePthreadMutexUnlock(&g_network_mutex);
    if(rc==1) {
        scePthreadMutexLock(&g_thumb_mutex);
        g_update_download_ready=0;
        snprintf(g_update_value,sizeof(g_update_value),"READY TO INSTALL");
        scePthreadMutexUnlock(&g_thumb_mutex);
        player_status_setf(
                 "VERIFIED PKG SAVED: %s",UPDATE_FINAL_PATH);
    } else {
        update_file_abort(&file_sink);
        scePthreadMutexLock(&g_thumb_mutex);
        if(rc==0) {
            snprintf(g_update_value,sizeof(g_update_value),"VERIFY FAILED");
        } else {
            /* Preserve the transport/OS return code on the TV screen.  The
               previous generic label hid whether the failure was HTTP,
               redirect, TLS, read, or local I/O. */
            snprintf(g_update_value,sizeof(g_update_value),"%.10s 0x%08X",
                     failure_stage,(uint32_t)rc);
            fprintf(stderr,"[UPDATE] download failed stage=%s rc=0x%08X initial_url=%s\n",
                    failure_stage,(uint32_t)rc,release.download_url);
        }
        scePthreadMutexUnlock(&g_thumb_mutex);
    }
    scePthreadMutexLock(&g_thumb_mutex);
    g_update_checking=0;
    scePthreadMutexUnlock(&g_thumb_mutex);
    return NULL;
}
static void *update_check_worker(void *unused) {
    char *body;
    size_t body_size=0;
    int32_t http_status=0;
    st_release_metadata_t release;
    int rc,cmp;
    (void)unused;
    body=(char *)malloc(65536u);
    if(!body) {
        scePthreadMutexLock(&g_thumb_mutex);
        snprintf(g_update_value,sizeof(g_update_value),"NO MEMORY");
        g_update_download_ready=0;
        g_update_checking=0;
        scePthreadMutexUnlock(&g_thumb_mutex);
        return NULL;
    }
    scePthreadMutexLock(&g_network_mutex);
    rc=smarttube_release_metadata_http_get(body,65536u,&body_size,&http_status);
    scePthreadMutexUnlock(&g_network_mutex);
    if(rc==0 && st_release_metadata_parse(body,body_size,&release)) {
        cmp=st_release_version_compare(release.version,SMARTTUBE_APP_VERSION);
        scePthreadMutexLock(&g_thumb_mutex);
        if(cmp>0) {
            g_update_release=release;
            g_update_download_ready=1;
            snprintf(g_update_value,sizeof(g_update_value),"UPDATE v%s",release.version);
        } else if(cmp==0) {
            g_update_download_ready=0;
            snprintf(g_update_value,sizeof(g_update_value),"UP TO DATE");
        } else if(cmp==-1) {
            /* A development/test build can be newer than the latest published
               release. That is a valid state, not a failed version check. */
            g_update_download_ready=0;
            snprintf(g_update_value,sizeof(g_update_value),"NEWER BUILD");
            fprintf(stderr,"[UPDATE] installed build is newer than latest release: installed=%s latest=v%s\\n",
                    SMARTTUBE_APP_VERSION,release.version);
        } else {
            /* cmp==-2 means one of the version strings was malformed. */
            g_update_download_ready=0;
            snprintf(g_update_value,sizeof(g_update_value),"VERSION CHECK ERROR");
            fprintf(stderr,"[UPDATE] version comparison failed: installed=%s latest=v%s cmp=%d\\n",
                    SMARTTUBE_APP_VERSION,release.version,cmp);
        }
        g_update_checking=0;
        scePthreadMutexUnlock(&g_thumb_mutex);
    } else {
        scePthreadMutexLock(&g_thumb_mutex);
        if(http_status) snprintf(g_update_value,sizeof(g_update_value),"HTTP %d ERROR",http_status);
        else snprintf(g_update_value,sizeof(g_update_value),"CHECK FAILED");
        g_update_download_ready=0;
        g_update_checking=0;
        scePthreadMutexUnlock(&g_thumb_mutex);
    }
    free(body);
    return NULL;
}
static void start_update_check(void) {
    if(!g_thumb_mutex_ready || !g_network_mutex_ready) {
        player_status_setf("UPDATE CHECKER INIT FAILED");
        return;
    }
    scePthreadMutexLock(&g_thumb_mutex);
    if(g_update_checking) {
        scePthreadMutexUnlock(&g_thumb_mutex);
        player_status_setf("UPDATE CHECK ALREADY RUNNING");
        return;
    }
    g_update_checking=1;
    g_update_download_ready=0;
    snprintf(g_update_value,sizeof(g_update_value),"CHECKING...");
    scePthreadMutexUnlock(&g_thumb_mutex);
    if(g_update_thread_started) {
        (void)scePthreadJoin(g_update_thread,NULL);
        g_update_thread_started=0;
    }
    if(scePthreadCreate(&g_update_thread,NULL,update_check_worker,NULL,"stb_update")!=0) {
        scePthreadMutexLock(&g_thumb_mutex);
        g_update_checking=0;
        snprintf(g_update_value,sizeof(g_update_value),"THREAD START FAILED");
        scePthreadMutexUnlock(&g_thumb_mutex);
        return;
    }
    g_update_thread_started=1;
}
static void start_update_download(void) {
    if(!g_thumb_mutex_ready || !g_network_mutex_ready) return;
    scePthreadMutexLock(&g_thumb_mutex);
    if(g_update_checking || !g_update_download_ready) {
        scePthreadMutexUnlock(&g_thumb_mutex);
        player_status_setf("CHECK FOR AN UPDATE FIRST");
        return;
    }
    g_update_checking=1;
    snprintf(g_update_value,sizeof(g_update_value),"PREPARING DOWNLOAD");
    scePthreadMutexUnlock(&g_thumb_mutex);
    if(g_update_thread_started) {
        (void)scePthreadJoin(g_update_thread,NULL);
        g_update_thread_started=0;
    }
    if(scePthreadCreate(&g_update_thread,NULL,update_download_worker,NULL,"stb_update")!=0) {
        scePthreadMutexLock(&g_thumb_mutex);
        g_update_checking=0;
        snprintf(g_update_value,sizeof(g_update_value),"THREAD START FAILED");
        scePthreadMutexUnlock(&g_thumb_mutex);
        return;
    }
    g_update_thread_started=1;
}

static void fetch_feed(void);
static void render(void);
static uint32_t *make_scaled_texture(const uint8_t *rgba,int sw,int sh,int dw,int dh) {
    uint32_t *out; int x,y;
    if(!rgba||sw<=0||sh<=0||dw<=0||dh<=0)return NULL;
    out=(uint32_t *)malloc((size_t)dw*(size_t)dh*sizeof(uint32_t));
    if(!out)return NULL;
    for(y=0;y<dh;y++) {
        float fy=((float)y+0.5f)*(float)sh/(float)dh-0.5f;
        int y0; float wy;
        if(fy<0.0f)fy=0.0f;
        if(fy>(float)(sh-1))fy=(float)(sh-1);
        y0=(int)fy; wy=fy-(float)y0;
        if(y0>=sh-1){y0=sh-1;wy=0.0f;}
        for(x=0;x<dw;x++) {
            float fx=((float)x+0.5f)*(float)sw/(float)dw-0.5f;
            int x0,x1,y1,c; float wx;
            uint32_t channels[3];
            if(fx<0.0f)fx=0.0f;
            if(fx>(float)(sw-1))fx=(float)(sw-1);
            x0=(int)fx; wx=fx-(float)x0;
            if(x0>=sw-1)wx=0.0f;
            x1=x0+1<sw?x0+1:x0; y1=y0+1<sh?y0+1:y0;
            for(c=0;c<3;c++) {
                float a=(float)rgba[((size_t)y0*sw+x0)*4u+(size_t)c];
                float b=(float)rgba[((size_t)y0*sw+x1)*4u+(size_t)c];
                float d=(float)rgba[((size_t)y1*sw+x0)*4u+(size_t)c];
                float e=(float)rgba[((size_t)y1*sw+x1)*4u+(size_t)c];
                float top=a+(b-a)*wx,bot=d+(e-d)*wx;
                channels[c]=(uint32_t)(top+(bot-top)*wy+0.5f);
            }
            out[(size_t)y*dw+(size_t)x]=0x80000000u|(channels[0]<<16)|(channels[1]<<8)|channels[2];
        }
    }
    return out;
}
static uint32_t *make_card_texture(const uint8_t *rgba,int sw,int sh) {
    return make_scaled_texture(rgba,sw,sh,TV_CARD_WIDTH,TV_CARD_HEIGHT);
}
static void draw_texture_sized(uint32_t *fb,int x,int y,int w,int h,const uint32_t *texture) {
    int row;
    if(!fb||!texture||x<0||y<0||w<=0||h<=0||x+w>SCREEN_W||y+h>SCREEN_H)return;
    for(row=0;row<h;row++)memcpy(fb+(size_t)(y+row)*SCREEN_W+(size_t)x,texture+(size_t)row*w,(size_t)w*sizeof(uint32_t));
}
static void draw_card_texture(uint32_t *fb,int x,int y,const uint32_t *texture) {
    int dx,dy;
    if(!fb||!texture)return;
    for(dy=0;dy<TV_CARD_HEIGHT;dy++)for(dx=0;dx<TV_CARD_WIDTH;dx++) {
        int cx=dx,cy=dy,outside=0,corner=16;
        if(dx<corner&&dy<corner){cx=corner-1-dx;cy=corner-1-dy;}
        else if(dx>=TV_CARD_WIDTH-corner&&dy<corner){cx=dx-(TV_CARD_WIDTH-corner);cy=corner-1-dy;}
        else if(dx<corner&&dy>=TV_CARD_HEIGHT-corner){cx=corner-1-dx;cy=dy-(TV_CARD_HEIGHT-corner);}
        else if(dx>=TV_CARD_WIDTH-corner&&dy>=TV_CARD_HEIGHT-corner){cx=dx-(TV_CARD_WIDTH-corner);cy=dy-(TV_CARD_HEIGHT-corner);}
        if((dx<corner||dx>=TV_CARD_WIDTH-corner)&&(dy<corner||dy>=TV_CARD_HEIGHT-corner)&&cx*cx+cy*cy>=corner*corner)outside=1;
        if(!outside)fb[(size_t)(y+dy)*SCREEN_W+(size_t)(x+dx)]=texture[(size_t)dy*TV_CARD_WIDTH+(size_t)dx];
    }
}
/* The selected card is enlarged from its worker-prepared texture.  Bilinear
   sampling keeps the 1.05x focus zoom smooth without doing disk or network I/O. */
static void draw_texture_bilinear(uint32_t *fb,int x,int y,int w,int h,
                                  const uint32_t *src,int sw,int sh) {
    int dx,dy;
    if(!fb||!src||w<=0||h<=0||sw<=0||sh<=0)return;
    for(dy=0;dy<h;dy++) {
        float fy=((float)dy+0.5f)*(float)sh/(float)h-0.5f;
        int y0,y1;float wy;
        if(fy<0.0f)fy=0.0f;if(fy>(float)(sh-1))fy=(float)(sh-1);
        y0=(int)fy;y1=y0+1<sh?y0+1:y0;wy=fy-(float)y0;
        for(dx=0;dx<w;dx++) {
            float fx=((float)dx+0.5f)*(float)sw/(float)w-0.5f;
            int x0,x1,c;float wx;uint32_t out=OPAQUE;
            if(fx<0.0f)fx=0.0f;if(fx>(float)(sw-1))fx=(float)(sw-1);
            x0=(int)fx;x1=x0+1<sw?x0+1:x0;wx=fx-(float)x0;
            for(c=0;c<3;c++) {
                int shift=16-c*8;
                float a=(float)((src[(size_t)y0*sw+x0]>>shift)&255u);
                float b=(float)((src[(size_t)y0*sw+x1]>>shift)&255u);
                float d=(float)((src[(size_t)y1*sw+x0]>>shift)&255u);
                float e=(float)((src[(size_t)y1*sw+x1]>>shift)&255u);
                float top=a+(b-a)*wx,bot=d+(e-d)*wx;
                uint32_t channel=(uint32_t)(top+(bot-top)*wy+0.5f);
                out|=channel<<(unsigned)shift;
            }
            {
                int corner=16,cx=dx,cy=dy,outside=0;
                if(dx<corner&&dy<corner){cx=corner-1-dx;cy=corner-1-dy;}
                else if(dx>=w-corner&&dy<corner){cx=dx-(w-corner);cy=corner-1-dy;}
                else if(dx<corner&&dy>=h-corner){cx=corner-1-dx;cy=dy-(h-corner);}
                else if(dx>=w-corner&&dy>=h-corner){cx=dx-(w-corner);cy=dy-(h-corner);}
                if((dx<corner||dx>=w-corner)&&(dy<corner||dy>=h-corner)&&cx*cx+cy*cy>=corner*corner)outside=1;
                if(!outside&&x+dx>=0&&y+dy>=0&&x+dx<SCREEN_W&&y+dy<SCREEN_H)
                    fb[(size_t)(y+dy)*SCREEN_W+(size_t)(x+dx)]=out;
            }
        }
    }
}

#define THUMB_CACHE_MAGIC "STBTHM1"
#define THUMB_CACHE_CARD_BYTES ((size_t)TV_CARD_WIDTH*(size_t)TV_CARD_HEIGHT*sizeof(uint32_t))
#define THUMB_CACHE_HERO_BYTES ((size_t)388u*216u*sizeof(uint32_t))
typedef struct thumb_cache_header {
    char magic[8];
    uint32_t card_width,card_height,hero_width,hero_height;
} thumb_cache_header_t;
static int thumbnail_cache_path(const char *video_id,char *path,size_t cap) {
    size_t i;
    if(!video_id||!path)return 0;
    for(i=0;video_id[i];i++) {
        unsigned char c=(unsigned char)video_id[i];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||
             (c>='0'&&c<='9')||c=='_'||c=='-'))return 0;
    }
    {
        int written=snprintf(path,cap,"/data/SmartTubePS4/thumb_%s.bin",video_id);
        return written>0 && (size_t)written<cap;
    }
}
static int thumbnail_cache_load(const char *video_id,uint32_t **card,uint32_t **hero) {
    char path[96]; FILE *file; thumb_cache_header_t header;
    uint32_t *card_pixels=NULL,*hero_pixels=NULL;
    *card=NULL;*hero=NULL;
    if(!thumbnail_cache_path(video_id,path,sizeof(path)))return 0;
    file=fopen(path,"rb");if(!file)return 0;
    if(fread(&header,1,sizeof(header),file)!=sizeof(header)||
       memcmp(header.magic,THUMB_CACHE_MAGIC,7)!=0||
       header.card_width!=TV_CARD_WIDTH||header.card_height!=TV_CARD_HEIGHT||
       header.hero_width!=388u||header.hero_height!=216u)goto fail;
    card_pixels=(uint32_t *)malloc(THUMB_CACHE_CARD_BYTES);
    hero_pixels=(uint32_t *)malloc(THUMB_CACHE_HERO_BYTES);
    if(!card_pixels||!hero_pixels||
       fread(card_pixels,1,THUMB_CACHE_CARD_BYTES,file)!=THUMB_CACHE_CARD_BYTES||
       fread(hero_pixels,1,THUMB_CACHE_HERO_BYTES,file)!=THUMB_CACHE_HERO_BYTES)
        goto fail;
    fclose(file);*card=card_pixels;*hero=hero_pixels;return 1;
fail:
    fclose(file);free(card_pixels);free(hero_pixels);return 0;
}
static void thumbnail_cache_save(const char *video_id,const uint32_t *card,const uint32_t *hero) {
    char path[96],temp[112]; FILE *file; thumb_cache_header_t header;
    if(!card||!hero||!thumbnail_cache_path(video_id,path,sizeof(path)))return;
    (void)mkdir("/data/SmartTubePS4",0700);
    if(snprintf(temp,sizeof(temp),"%s.tmp",path)<=0)return;
    memset(&header,0,sizeof(header));memcpy(header.magic,THUMB_CACHE_MAGIC,7);
    header.card_width=TV_CARD_WIDTH;header.card_height=TV_CARD_HEIGHT;
    header.hero_width=388u;header.hero_height=216u;
    file=fopen(temp,"wb");if(!file)return;
    if(fwrite(&header,1,sizeof(header),file)!=sizeof(header)||
       fwrite(card,1,THUMB_CACHE_CARD_BYTES,file)!=THUMB_CACHE_CARD_BYTES||
       fwrite(hero,1,THUMB_CACHE_HERO_BYTES,file)!=THUMB_CACHE_HERO_BYTES||
       fflush(file)!=0) {
        fclose(file);remove(temp);return;
    }
    if(fclose(file)!=0){remove(temp);return;}
    if(rename(temp,path)!=0)remove(temp);
}
static int thumbnail_fetch_locked(const char *url,uint8_t *encoded,size_t cap,size_t *size) {
    int rc;
    scePthreadMutexLock(&g_network_mutex);
    rc=smarttube_thumbnail_http_get(url,encoded,cap,size);
    scePthreadMutexUnlock(&g_network_mutex);
    return rc;
}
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
        {
            uint32_t *cached_card=NULL,*cached_hero=NULL;
            if(thumbnail_cache_load(job.video_id,&cached_card,&cached_hero)) {
                scePthreadMutexLock(&g_thumb_mutex);
                for(i=0;i<g_video_count;i++) {
                    if(strcmp(g_videos[i].id,job.video_id)==0 && !g_videos[i].thumb_texture) {
                        g_videos[i].thumb_texture=cached_card;cached_card=NULL;
                        if(i==0){g_videos[i].hero_texture=cached_hero;cached_hero=NULL;}
                        break;
                    }
                }
                scePthreadMutexUnlock(&g_thumb_mutex);
                free(cached_card);free(cached_hero);
                continue;
            }
        }
        encoded=(uint8_t *)malloc(THUMBNAIL_ENCODED_CAP);
        if(encoded) {
            int fetched=thumbnail_fetch_locked(job.url,encoded,THUMBNAIL_ENCODED_CAP,&encoded_size);
            smarttube_boot_log("[THUMB] primary decode begin id=%s fetched=%d bytes=%u",job.video_id,fetched,(unsigned)encoded_size);
            int decoded_ok=(fetched==0)?smarttube_thumbnail_decode_jpeg(encoded,encoded_size,&decoded,&width,&height):-1;
            smarttube_boot_log("[THUMB] primary decode rc=%d size=%dx%d",decoded_ok,decoded_ok==0?width:0,decoded_ok==0?height:0);
            if(decoded_ok!=0) {
                static const char *fallback_quality[]={"hqdefault","mqdefault"};
                char fallback_url[INNERTUBE_THUMBNAIL_CAP];
                int quality;
                for(quality=0;quality<2 && decoded_ok!=0;quality++) {
                    encoded_size=0;
                    (void)snprintf(fallback_url,sizeof(fallback_url),
                        "https://i.ytimg.com/vi/%s/%s.jpg",job.video_id,fallback_quality[quality]);
                    if(thumbnail_fetch_locked(fallback_url,encoded,THUMBNAIL_ENCODED_CAP,&encoded_size)==0) {
                        smarttube_boot_log("[THUMB] fallback decode begin quality=%s bytes=%u",fallback_quality[quality],(unsigned)encoded_size);
                        decoded_ok=smarttube_thumbnail_decode_jpeg(encoded,encoded_size,&decoded,&width,&height);
                        smarttube_boot_log("[THUMB] fallback decode rc=%d",decoded_ok);
                    }
                }
            }
            if(decoded_ok==0) {
            /* Scaling is CPU-heavy; keep it outside the render/worker mutex. */
            smarttube_boot_log("[THUMB] texture generation begin id=%s decoded=%dx%d",job.video_id,width,height);
            uint32_t *texture=make_card_texture(decoded,width,height);
            uint32_t *hero_texture=make_scaled_texture(decoded,width,height,388,216);
            smarttube_boot_log("[THUMB] texture generation result card=%s hero=%s",texture?"ok":"failed",hero_texture?"ok":"failed");
            if(texture&&hero_texture)thumbnail_cache_save(job.video_id,texture,hero_texture);
            smarttube_boot_log("[THUMB] publishing prepared textures id=%s",job.video_id);
            scePthreadMutexLock(&g_thumb_mutex);
            for(i=0;i<g_video_count;i++) {
                if(strcmp(g_videos[i].id,job.video_id)==0 && !g_videos[i].thumb_pixels) {
                    g_videos[i].thumb_pixels=decoded; g_videos[i].thumb_w=width; g_videos[i].thumb_h=height;
                    g_videos[i].thumb_texture=texture; texture=NULL;
                    if(i==0){g_videos[i].hero_texture=hero_texture;hero_texture=NULL;}
                    decoded=NULL; break;
                }
            }
            free(texture); free(hero_texture);
            scePthreadMutexUnlock(&g_thumb_mutex);
            smarttube_boot_log("[THUMB] texture publish complete id=%s",job.video_id);
            }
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
        if(g_videos[i].thumb_pixels || g_videos[i].thumb_texture) continue;
        (void)snprintf(url,sizeof(url),"https://i.ytimg.com/vi/%s/maxresdefault.jpg",g_videos[i].id);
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
        for(i=0;i<g_video_count;i++) { smarttube_thumbnail_free(g_videos[i].thumb_pixels); free(g_videos[i].thumb_texture); free(g_videos[i].hero_texture); g_videos[i].thumb_pixels=NULL; g_videos[i].thumb_texture=NULL; g_videos[i].hero_texture=NULL; }
        scePthreadMutexUnlock(&g_thumb_mutex);
        (void)scePthreadMutexDestroy(&g_thumb_mutex);
        g_thumb_mutex_ready=0;
    }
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
    int32_t rc;
    memset(&p, 0, sizeof(p)); p.priority = 0x2BC;
    rc = sceUserServiceInitialize(&p);
    startup_diag("USER_SERVICE_INIT", rc);
    rc = sceUserServiceGetInitialUser(&g_user_id);
    startup_diag("GET_INITIAL_USER", rc);
    if (rc != 0 || g_user_id < 0) g_user_id = -1;
}
static void init_controller(void) {
    int32_t rc;
    if (!g_pad_initialized) {
        rc = scePadInit();
        startup_diag("PAD_INIT", rc);
        if (rc == 0) g_pad_initialized = 1;
    }
    if (g_pad_initialized && g_user_id >= 0 && g_pad_handle < 0) {
        g_pad_handle = scePadOpen(g_user_id, ORBIS_PAD_PORT_TYPE_STANDARD, 0, NULL);
        startup_diag("PAD_OPEN", g_pad_handle);
    }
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
    startup_diag("VIDEO_OUT_OPEN", g_video_handle);
    if (g_video_handle < 0) return g_video_handle;
    g_video_mem_size = ((fs * FRAME_BUFFER_COUNT + FRAME_BUFFER_ALIGN - 1) / FRAME_BUFFER_ALIGN) * FRAME_BUFFER_ALIGN;
    rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), g_video_mem_size, FRAME_BUFFER_ALIGN, 3, &g_video_mem_offset);
    startup_diag("VIDEO_MEMORY_ALLOC", rc);
    if (rc < 0) {
        /* No allocation succeeded: do not release an uninitialized direct-memory offset. */
        g_video_mem_size = 0;
        shutdown_video();
        return rc;
    }
    rc = sceKernelMapDirectMemory(&g_video_mem, g_video_mem_size, 0x33, 0, g_video_mem_offset, FRAME_BUFFER_ALIGN);
    startup_diag("VIDEO_MEMORY_MAP", rc);
    if (rc < 0) { g_video_mem = NULL; shutdown_video(); return rc; }
    memset(g_video_mem, 0, g_video_mem_size);
    for (i = 0; i < FRAME_BUFFER_COUNT; ++i) g_frames[i] = (uint32_t *)((uint8_t *)g_video_mem + fs * i);
    sceVideoOutSetBufferAttribute(&a, VIDEO_PIXEL_FORMAT, VIDEO_TILING_LINEAR, VIDEO_ASPECT_RATIO_16_9, SCREEN_W, SCREEN_H, SCREEN_W);
    rc = sceVideoOutRegisterBuffers(g_video_handle, 0, (void *const *)g_frames, FRAME_BUFFER_COUNT, &a);
    startup_diag("VIDEO_BUFFER_REGISTER", rc);
    if (rc < 0) { shutdown_video(); return rc; }
    return 0;
}

/* Normalize YouTube text for the bundled ASCII-oriented TV font. */
static void sanitize_display_text(char *out,size_t cap,const char *in) {
    size_t n=0;
    int pending_space=0;
    if(!out||cap==0)return;
    out[0]='\0';
    if(!in)return;
    while(*in && n+1<cap) {
        unsigned char c=(unsigned char)*in++;
        if(c>=0x80 || c<0x20 || c==0x7f) continue;
        if(c==' ' || c=='\t') { if(n)pending_space=1; continue; }
        if(c=='#' && n && out[n-1]!=' ' && n+1<cap) out[n++]=' ';
        if(pending_space && n && out[n-1]!=' ' && n+1<cap) out[n++]=' ';
        pending_space=0;
        out[n++]=(char)c;
    }
    while(n && out[n-1]==' ')--n;
    out[n]='\0';
}

static void compact_stats(const char *src,char *out,size_t cap,int published);
static void layout_video_text(VideoItem *v) {
    const char *p=v->title;
    int line;
    for(line=0;line<2;line++) {
        char candidate[TITLE_CAPACITY];
        int n=0,last_space=-1;
        candidate[0]='\0';
        while(p[n] && n<64 && n<(int)sizeof(candidate)-5) {
            candidate[n]=p[n];candidate[n+1]='\0';
            if(font_renderer_measure(candidate,24)>TV_CARD_WIDTH-52) {
                if(last_space>0)n=last_space;
                break;
            }
            if(p[n]==' ')last_space=n;
            ++n;
        }
        if(p[n] && n>=64 && last_space>0)n=last_space;
        while(n>0 && p[n-1]==' ')--n;
        if(n<=0 && *p)n=1;
        if(line==1 && p[n]) {
            while(n>0) {
                memcpy(candidate,p,(size_t)n);candidate[n]='\0';
                if(strlen(candidate)+3<sizeof(candidate))strcat(candidate,"...");
                if(font_renderer_measure(candidate,24)<=TV_CARD_WIDTH)break;
                if(last_space>0 && n>last_space)n=last_space;
                else --n;
            }
            if(n>0) {
                memcpy(v->title_lines[line],p,(size_t)n);
                v->title_lines[line][n]='\0';
                strncat(v->title_lines[line],"...",sizeof(v->title_lines[line])-strlen(v->title_lines[line])-1);
            }
            break;
        }
        if(n>0) {
            memcpy(v->title_lines[line],p,(size_t)n);
            v->title_lines[line][n]='\0';
        }
        p+=n;
        while(*p==' ')++p;
    }
    compact_stats(v->views,v->views_compact,sizeof(v->views_compact),0);
    compact_stats(v->published_time,v->published_compact,sizeof(v->published_compact),1);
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
    sanitize_display_text(v->title,sizeof(v->title),item->title[0]?item->title:"YOUTUBE VIDEO");
    sanitize_display_text(v->channel,sizeof(v->channel),item->channel);
    snprintf(v->views,sizeof(v->views),"%s",item->view_count);
    snprintf(v->published_time,sizeof(v->published_time),"%s",item->published_time);
    snprintf(v->duration,sizeof(v->duration),"%s",item->duration);
    snprintf(v->thumbnail_url,sizeof(v->thumbnail_url),"%s",item->thumbnail_url);
    layout_video_text(v);
    return 1;
}
/* Resolve and initialize AvPlayer away from the render/controller loop.
   The UI thread owns input and frame submission; this worker owns network
   resolution and the potentially slow AvPlayer READY wait. */
static void *playback_start_worker(void *unused) {
    int rc;
    char stream_url[16384],audio_url[16384],reason[112];
    (void)unused;
    player_view_stop(&g_native_player);
    smarttube_network_lock();
    rc=youtube_stream_resolve(g_playback_video_id,g_playback_quality,
                              stream_url,sizeof(stream_url),
                              audio_url,sizeof(audio_url),reason,sizeof(reason));
    smarttube_network_unlock();
    if(rc<0) {
        player_status_setf("STREAM RESOLVE FAILED: %.96s",reason);
        smarttube_boot_log("[STREAM] resolve failed video=%s rc=%d reason=%s",
                           g_playback_video_id,rc,reason);
        playback_busy_store(0);
        return NULL;
    }
    smarttube_boot_log("[STREAM] playback source selected result=%d mode=%s reason=%s video_url_bytes=%u audio_url_bytes=%u",
        rc,rc==2?"ADAPTIVE_H264_AAC_PAIR":
        (strstr(reason,"HLS MANIFEST")?"HLS_SINGLE_SOURCE":"PROGRESSIVE_MUXED_MP4"),
        reason,(unsigned)strlen(stream_url),(unsigned)strlen(audio_url));
    if(rc==2) {
        player_status_setf("OPENING ADAPTIVE VIDEO + AUDIO...");
        smarttube_boot_log("[STREAM] starting dual AvPlayer adaptive pair");
        rc=player_view_start_adaptive(&g_native_player,&g_native_audio_player,
                                      stream_url,audio_url);
    } else {
        player_status_setf("%s",
             strstr(reason,"HLS MANIFEST")?"OPENING HLS STREAM":"OPENING H264/AAC STREAM");
        rc=strstr(reason,"HLS MANIFEST")
           ?player_view_start_direct(&g_native_player,stream_url)
           :player_view_start(&g_native_player,stream_url);
    }
    if(rc!=0) {
        /* A READY or Start failure can leave one or both handles initialized. */
        player_view_stop(&g_native_player);
        player_view_stop(&g_native_audio_player);
        player_status_setf("AVPLAYER ERROR: %d / 0x%08X",rc,(uint32_t)rc);
        smarttube_boot_log("[AVPLAYER] playback start failed rc=%d hex=0x%08X",rc,(uint32_t)rc);
    } else {
        player_status_setf("PLAYING");
        smarttube_boot_log("[AVPLAYER] playback start complete mode=%s",
                           strstr(reason,"ADAPTIVE")?"DUAL_ADAPTIVE":"SINGLE_SOURCE");
    }
    playback_busy_store(0);
    return NULL;
}
static int launch_selected_video(void) {
    if(g_selected<0||g_selected>=g_video_count) {
        player_status_setf("NO VIDEO SELECTED");
        return -1;
    }
    if(playback_busy_load()) {
        player_status_setf("VIDEO START ALREADY IN PROGRESS");
        return -1;
    }
    if(g_playback_thread_started) {
        (void)scePthreadJoin(g_playback_thread,NULL);
        g_playback_thread_started=0;
    }
    snprintf(g_playback_video_id,sizeof(g_playback_video_id),"%s",g_videos[g_selected].id);
    g_playback_quality=g_default_quality;
    player_status_setf("RESOLVING YOUTUBE STREAM...");
    playback_busy_store(1);
    {
        OrbisPthreadAttr attr;
        int attr_rc=scePthreadAttrInit(&attr);
        if(attr_rc==0) {
            attr_rc=scePthreadAttrSetstacksize(&attr,512u*1024u);
            if(attr_rc==0) {
                attr_rc=scePthreadCreate(&g_playback_thread,&attr,playback_start_worker,NULL,"stb_playback");
            }
            (void)scePthreadAttrDestroy(&attr);
        }
        if(attr_rc!=0) {
            playback_busy_store(0);
            player_status_setf("PLAYBACK WORKER START FAILED: %d",attr_rc);
            return -1;
        }
    }
    g_playback_thread_started=1;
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
            free(g_videos[old].thumb_texture);
            free(g_videos[old].hero_texture);
            g_videos[old].thumb_pixels=NULL; g_videos[old].thumb_texture=NULL; g_videos[old].hero_texture=NULL;
        }
        g_video_count=0;
        scePthreadMutexUnlock(&g_thumb_mutex);
    } else { g_video_count=0; g_thumb_page=-1; }
    g_selected=g_scroll=0;
    g_status[0]='\0';
    scePthreadMutexLock(&g_network_mutex);
    (void)feed_fetch_search(smarttube_http_transport(),
        g_custom_search[0]?g_custom_search:g_searches[g_search_index],
        &g_results, &g_diag);
    scePthreadMutexUnlock(&g_network_mutex);
    if(g_thumb_mutex_ready) scePthreadMutexLock(&g_thumb_mutex);
    for (i=0;i<g_results.count&&g_video_count<MAX_VIDEOS;++i)
        (void)add_video(&g_results.items[i]);
    if(g_thumb_mutex_ready) scePthreadMutexUnlock(&g_thumb_mutex);
    (void)feed_format_status(&g_diag, g_status, sizeof(g_status));
    startup_diag("INITIAL_FEED", g_diag.code);
    thumbnail_queue_visible();
    startup_diag("THUMBNAIL_WORKER_STARTED", g_thumb_thread_started);
}

/* Compact 5x7 font glyphs: digits, letters, and the punctuation the status
   line needs (= _ > < : / . ? -). Column-major, bit 0 is the top row. */
static uint32_t rgb(int r,int g,int b){return OPAQUE|((uint32_t)r<<16)|((uint32_t)g<<8)|(uint32_t)b;}
static void pixel(uint32_t *fb,int x,int y,uint32_t c){if(x>=0&&y>=0&&x<SCREEN_W&&y<SCREEN_H)fb[(size_t)y*SCREEN_W+x]=c;}
static void fill(uint32_t *fb,int x,int y,int w,int h,uint32_t c){int a,b;for(b=y;b<y+h;b++)for(a=x;a<x+w;a++)pixel(fb,a,b,c);}
static int ui_font_size(int scale) {
    if(scale<=1)return 18;
    if(scale==2)return 24;
    if(scale==3)return 34;
    return 44;
}
static void text(uint32_t *fb,int x,int y,const char *s,int scale,uint32_t color) {
    (void)font_renderer_draw(fb,SCREEN_W,SCREEN_H,x,y,s,ui_font_size(scale),color,SCREEN_W);
}
static void text_clipped(uint32_t *fb,int x,int y,const char *s,int scale,
                         uint32_t color,int clip_right) {
    (void)font_renderer_draw(fb,SCREEN_W,SCREEN_H,x,y,s,ui_font_size(scale),color,clip_right);
}
static void draw_circle(uint32_t *fb,int cx,int cy,int radius,uint32_t color);
static int draw_ellipsis(uint32_t *fb,int x,int y,const char *value,int scale,
                          uint32_t color,int right) {
    char out[160];
    size_t keep,len;
    int px=ui_font_size(scale),max_width=right-x;
    if(max_width<=0 || !value)return 0;
    len=strlen(value);
    if(font_renderer_measure(value,px)<=max_width) {
        text_clipped(fb,x,y,value,scale,color,right);
        return font_renderer_measure(value,px);
    }
    keep=len<sizeof(out)-4?len:sizeof(out)-4;
    while(keep>0) {
        memcpy(out,value,keep);
        out[keep]='.';out[keep+1]='.';out[keep+2]='.';out[keep+3]='\0';
        if(font_renderer_measure(out,px)<=max_width)break;
        --keep;
    }
    if(keep==0)return 0;
    text_clipped(fb,x,y,out,scale,color,right);
    return font_renderer_measure(out,px);
}
static void compact_stats(const char *src,char *out,size_t cap,int published) {
    char num[32];size_t n=0;const char *p=src;double v;
    while(*p&&n+1<sizeof(num)&&((*p>='0'&&*p<='9')||*p=='.'||(!published&&*p==','))){if(*p!=',')num[n++]=*p;p++;}
    num[n]='\0';
    if(!n){snprintf(out,cap,"%s",src);return;}
    v=strtod(num,NULL);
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
    const char *parts[3];int i,cursor=x,w;uint32_t c=rgb(148,163,184);
    parts[0]=item->channel;parts[1]=item->views_compact;parts[2]=item->published_compact;
    for(i=0;i<3;i++){if(!parts[i][0]||cursor>=right)continue;
        if(i){draw_circle(fb,cursor+5,y+7,2,c);cursor+=14;}
        w=draw_ellipsis(fb,cursor,y,parts[i],1,c,right);cursor+=w;if(cursor>=right)break;}
}
static void draw_circle(uint32_t *fb,int cx,int cy,int radius,uint32_t color) {
    int x,y;
    for(y=-radius;y<=radius;y++) for(x=-radius;x<=radius;x++)
        if(x*x+y*y<=radius*radius) pixel(fb,cx+x,cy+y,color);
}
static void draw_profile_avatar(uint32_t *fb,int cx,int cy,int radius,
                                const uint8_t *rgba,int width,int height) {
    int dx,dy,diameter=radius*2;
    if(!rgba||width<=0||height<=0)return;
    for(dy=-radius;dy<radius;dy++)for(dx=-radius;dx<radius;dx++){
        int sx,sy;
        if(dx*dx+dy*dy>=radius*radius)continue;
        sx=((dx+radius)*width)/diameter;
        sy=((dy+radius)*height)/diameter;
        if(sx<0)sx=0;if(sx>=width)sx=width-1;
        if(sy<0)sy=0;if(sy>=height)sy=height-1;
        {
            const uint8_t *p=rgba+((size_t)sy*(size_t)width+(size_t)sx)*4u;
            pixel(fb,cx+dx,cy+dy,OPAQUE|((uint32_t)p[0]<<16)|((uint32_t)p[1]<<8)|(uint32_t)p[2]);
        }
    }
}
static void draw_play_mark(uint32_t *fb,int cx,int cy,uint32_t color) {
    int dy;
    for(dy=-12;dy<=12;dy++) {
        int abs_y=dy<0?-dy:dy;
        int inset=(abs_y*20)/24;
        int left=cx-8+inset;
        int right=cx+12-inset;
        if(right>=left)fill(fb,left,cy+dy,right-left+1,1,color);
    }
}
static void draw_nav_icon(uint32_t *fb,int x,int y,int index,uint32_t color) {
    /* Small, high-contrast geometric glyphs; kept primitive for the PS4 framebuffer. */
    switch(index) {
        case 0: fill(fb,x+3,y+8,18,13,color); fill(fb,x,y+5,24,3,color); break;
        case 1: draw_play_mark(fb,x+12,y+12,color); break;
        case 2: draw_circle(fb,x+12,y+9,7,color); fill(fb,x+4,y+17,16,3,color); break;
        case 3: fill(fb,x+2,y+3,20,17,color); fill(fb,x+10,y,4,23,rgb(255,0,51)); break;
        case 4: draw_circle(fb,x+12,y+11,9,color); draw_circle(fb,x+12,y+11,4,rgb(255,0,51)); break;
        case 5: fill(fb,x+2,y+3,20,17,color); fill(fb,x+8,y+7,8,9,rgb(255,0,51)); break;
        case 6: fill(fb,x+2,y+2,20,20,color); fill(fb,x+6,y+6,12,2,rgb(255,0,51)); fill(fb,x+6,y+11,12,2,rgb(255,0,51)); break;
        case 7: draw_circle(fb,x+12,y+11,9,color); fill(fb,x+10,y+2,4,18,rgb(255,0,51)); break;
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
static void blend_pixel(uint32_t *fb,int x,int y,uint32_t color,int alpha) {
    uint32_t dst;
    int inv,rr,gg,bb,dr,dg,db;
    if(x<0||y<0||x>=SCREEN_W||y>=SCREEN_H||alpha<=0)return;
    if(alpha>255)alpha=255;
    dst=fb[(size_t)y*SCREEN_W+(size_t)x];inv=255-alpha;
    rr=(int)((color>>16)&255u);gg=(int)((color>>8)&255u);bb=(int)(color&255u);
    dr=(int)((dst>>16)&255u);dg=(int)((dst>>8)&255u);db=(int)(dst&255u);
    fb[(size_t)y*SCREEN_W+(size_t)x]=OPAQUE|
        (uint32_t)(((rr*alpha+dr*inv+127)/255)<<16)|
        (uint32_t)(((gg*alpha+dg*inv+127)/255)<<8)|
        (uint32_t)((bb*alpha+db*inv+127)/255);
}
static void draw_pill(uint32_t *fb,int x,int y,int w,int h,uint32_t fill_color,
                      uint32_t border_color) {
    draw_round_rect(fb,x,y,w,h,h/2,fill_color);
    draw_round_rect(fb,x,y,w,1,1,border_color);
    draw_round_rect(fb,x,y+h-1,w,1,1,border_color);
}
static void draw_translucent_round_rect(uint32_t *fb,int x,int y,int w,int h,int radius,
                                        uint32_t color,int alpha) {
    int dx,dy;
    for(dy=0;dy<h;dy++)for(dx=0;dx<w;dx++) {
        int cx=dx,cy=dy,outside=0;
        if(dx<radius&&dy<radius){cx=radius-1-dx;cy=radius-1-dy;}
        else if(dx>=w-radius&&dy<radius){cx=dx-(w-radius);cy=radius-1-dy;}
        else if(dx<radius&&dy>=h-radius){cx=radius-1-dx;cy=dy-(h-radius);}
        else if(dx>=w-radius&&dy>=h-radius){cx=dx-(w-radius);cy=dy-(h-radius);}
        if((dx<radius||dx>=w-radius)&&(dy<radius||dy>=h-radius)&&cx*cx+cy*cy>=radius*radius)outside=1;
        if(!outside)blend_pixel(fb,x+dx,y+dy,color,alpha);
    }
}
static void draw_hero_banner(uint32_t *fb,int x,int y,int w,int h) {
    const int art_w=392;
    const char *views,*published;
    int i;
    draw_round_rect(fb,x,y,w,h,18,(g_selected==0&&!g_focus_sidebar)?rgb(255,0,51):rgb(38,42,52));
    draw_round_rect(fb,x+2,y+2,w-4,h-4,16,rgb(24,26,32));
    if(g_video_count>0) {
        const uint32_t *hero_texture=NULL;
        if(g_thumb_mutex_ready)scePthreadMutexLock(&g_thumb_mutex);
        hero_texture=g_videos[0].hero_texture;
        if(g_thumb_mutex_ready)scePthreadMutexUnlock(&g_thumb_mutex);
        if(hero_texture)draw_texture_sized(fb,x+2,y+2,art_w-4,h-4,hero_texture);
        else draw_round_rect(fb,x+2,y+2,art_w-4,h-4,16,rgb(24,26,32));
    } else draw_round_rect(fb,x+2,y+2,art_w-4,h-4,16,rgb(24,26,32));
    for(i=0;i<190;i++) {
        int alpha=(i*210)/190;
        int yy;
        for(yy=0;yy<h-4;yy++)blend_pixel(fb,x+art_w-2+i,y+2+yy,rgb(24,26,32),alpha);
    }
    draw_pill(fb,x+art_w+42,y+24,126,30,rgb(24,26,32),rgb(38,42,52));
    text(fb,x+art_w+58,y+30,"FEATURED",1,rgb(255,0,51));
    if(g_video_count>0) {
        draw_ellipsis(fb,x+art_w+42,y+68,g_videos[0].title,3,rgb(248,250,252),x+w-28);
        views=g_videos[0].views_compact;
        published=g_videos[0].published_compact;
        draw_pill(fb,x+art_w+42,y+130,190,34,rgb(24,26,32),rgb(38,42,52));
        text_clipped(fb,x+art_w+56,y+138,g_videos[0].channel,1,rgb(148,163,184),x+w-24);
        draw_pill(fb,x+art_w+244,y+130,170,34,rgb(24,26,32),rgb(38,42,52));
        text(fb,x+art_w+258,y+138,views,1,rgb(148,163,184));
        draw_pill(fb,x+art_w+430,y+130,144,34,rgb(24,26,32),rgb(38,42,52));
        text(fb,x+art_w+444,y+138,published,1,rgb(148,163,184));
        draw_pill(fb,x+art_w+42,y+176,184,36,rgb(255,0,51),rgb(255,0,51));
        text(fb,x+art_w+72,y+184,"WATCH NOW",1,rgb(255,255,255));
    } else {
        text(fb,x+art_w+42,y+72,"YOUR NEXT FAVORITE",3,rgb(248,250,252));
        text(fb,x+art_w+42,y+128,"Featured videos appear here",1,rgb(148,163,184));
    }
}
static void draw_empty_state(uint32_t *fb,int x,int y,const char *title) {
    draw_circle(fb,x,y,78,rgb(24,26,32));
    draw_circle(fb,x,y,60,rgb(38,42,52));
    draw_cloud(fb,x,y,rgb(148,163,184));
    text(fb,x-190,y+100,title,3,rgb(248,250,252));
    text(fb,x-215,y+158,"1. CHECK YOUR INTERNET CONNECTION",1,rgb(148,163,184));
    text(fb,x-215,y+190,"2. SIGN IN TO YOUR YOUTUBE ACCOUNT",1,rgb(148,163,184));
    text(fb,x-215,y+222,"3. TRY AGAIN LATER",1,rgb(148,163,184));
}
static void render(void) {
    static int last_logged_page=-1;
    uint32_t *fb=g_frames[g_frame_index];
    int row,col,first,hero,rows_to_draw;
    st_profile_snapshot_t current_profile;
    smarttube_profile_snapshot(&current_profile);
    if(last_logged_page!=g_search_index) {
        smarttube_boot_log("[UI] entering page index=%d (%s)",g_search_index,g_search_index==13?"SETTINGS":"HOME/FEED");
        last_logged_page=g_search_index;
    }
    const int sidebar_w=g_focus_sidebar?TV_SIDEBAR_WIDTH:72;
    const int card_w=TV_CARD_WIDTH,thumb_h=TV_CARD_HEIGHT;
    const int main_x=sidebar_w+TV_SAFE_HORIZONTAL-(g_safe_area_enabled?0:TV_SAFE_HORIZONTAL);
    const int card_x[3]={main_x,main_x+TV_CARD_WIDTH+TV_CARD_GAP,
                         main_x+2*(TV_CARD_WIDTH+TV_CARD_GAP)};
    const int shelf_y[2]={226,620};
    if(!fb)return;
    fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(11,13,17));
    fill(fb,0,0,sidebar_w,SCREEN_H,rgb(11,13,17));
    fill(fb,sidebar_w-1,0,1,SCREEN_H,rgb(38,42,52));

    /* Compact icon rail; expand while D-pad focus is inside navigation. */
    draw_circle(fb,36,88,27,rgb(24,26,32));
    if(g_focus_sidebar&&g_search_focus)draw_circle(fb,36,88,30,rgb(255,255,255));
    draw_circle(fb,30,82,9,rgb(248,250,252));
    draw_circle(fb,30,82,5,rgb(24,26,32));
    fill(fb,36,89,12,3,rgb(248,250,252));
    draw_circle(fb,36,166,29,rgb(38,42,52));
    if(current_profile.avatar_pixels && current_profile.avatar_width>0 && current_profile.avatar_height>0)
        draw_profile_avatar(fb,36,166,25,current_profile.avatar_pixels,current_profile.avatar_width,current_profile.avatar_height);
    else { draw_circle(fb,36,157,9,rgb(248,250,252)); draw_round_rect(fb,20,168,32,16,8,rgb(248,250,252)); }
    if(g_focus_sidebar) {
        text(fb,90,147,"SMARTTUBE",2,rgb(248,250,252));
        text(fb,90,176,"YOUTUBE TV",1,rgb(148,163,184));
    }
    for(col=0;col<14;col++) {
        int yy=TV_SIDEBAR_ROW_START+col*TV_SIDEBAR_ROW_STEP;
        uint32_t fg=(col==g_sidebar_selected)?rgb(248,250,252):rgb(148,163,184);
        int icon_x=g_focus_sidebar?68:24;
        if(col==g_sidebar_selected) {
            draw_round_rect(fb,g_focus_sidebar?14:7,yy-5,g_focus_sidebar?352:58,TV_SIDEBAR_ROW_HEIGHT+10,18,rgb(255,255,255));
            draw_round_rect(fb,g_focus_sidebar?18:10,yy-1,g_focus_sidebar?344:52,TV_SIDEBAR_ROW_HEIGHT+2,16,rgb(24,26,32));
            draw_round_rect(fb,g_focus_sidebar?18:10,yy+8,4,34,2,rgb(255,0,51));
            fg=rgb(248,250,252);
        }
        draw_nav_icon(fb,icon_x,yy+13,col,fg);
        if(g_focus_sidebar)text(fb,112,yy+14,g_nav_labels[col],2,fg);
    }
    {
        static const char *weekday[7]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
        static const char *month[12]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
        TimeTable local_dt;
        char clock_text[32]="--:--",date_text[40]="";
        memset(&local_dt,0,sizeof(local_dt));
        sceRtcGetCurrentClockLocalTime(&local_dt);
        if(local_dt.month>=1 && local_dt.month<=12 &&
           local_dt.day>=1 && local_dt.day<=31) {
            int hour=local_dt.hour%12;
            int wday;
            if(hour==0)hour=12;
            {
                int y=(int)local_dt.year,m=(int)local_dt.month,d=(int)local_dt.day;
                static const int offsets[]={0,3,2,5,0,3,5,1,4,6,2,4};
                if(m<3)--y;
                wday=(y+y/4-y/100+y/400+offsets[m-1]+d)%7;
            }
            (void)snprintf(clock_text,sizeof(clock_text),"%02d:%02u %s",
                hour,(unsigned)local_dt.minute,local_dt.hour>=12?"PM":"AM");
            (void)snprintf(date_text,sizeof(date_text),"%s, %s %u",
                weekday[wday],month[local_dt.month-1],(unsigned)local_dt.day);
        }
        draw_pill(fb,1190,52,240,54,rgb(24,26,32),rgb(38,42,52));
        text(fb,1222,66,"SEARCH",2,rgb(248,250,252));
        text(fb,1510,47,date_text,1,rgb(148,163,184));
        text(fb,1510,75,clock_text,2,rgb(248,250,252));
        draw_round_rect(fb,1780,48,72,64,18,rgb(255,0,51));
        if(current_profile.avatar_pixels && current_profile.avatar_width>0 && current_profile.avatar_height>0)
            draw_profile_avatar(fb,1816,80,27,current_profile.avatar_pixels,
                                current_profile.avatar_width,current_profile.avatar_height);
        else {
            draw_round_rect(fb,1782,50,68,30,15,rgb(255,0,51));
            text(fb,1801,62,"S",3,rgb(255,255,255));
        }
    }

    hero=(g_search_index==0 && g_selected==0 && !g_search_overlay);
    if(hero)draw_hero_banner(fb,main_x,132,TV_CARD_X2+TV_CARD_WIDTH-TV_CARD_X0,220);
    if(!g_search_overlay && g_search_index!=13) {
        first=(g_selected/6)*6;
        rows_to_draw=hero?1:2;
        for(row=0;row<rows_to_draw;row++) {
            int shelf_first=hero?1+row*3:first+row*3;
            const char *shelf_title="MORE TO EXPLORE";
            int sy=hero?420:shelf_y[row];
            if(row==0)shelf_title=(g_search_index==0)?"YOUR NEXT WATCH":"RECOMMENDED";
            else if(g_search_index==2||g_search_index==9)shelf_title="FOR THE FAMILY";
            else if(g_search_index==5)shelf_title="GAMING";
            else if(g_search_index==7)shelf_title="MUSIC";
            else if(g_search_index==3)shelf_title="SPORTS";
            else if(g_search_index==4)shelf_title="LIVE";
            text(fb,card_x[0],sy-40,shelf_title,2,rgb(248,250,252));
            for(col=0;col<3;col++) {
                int idx=shelf_first+col,x=card_x[col],y=sy;
                int selected=(idx==g_selected&&!g_focus_sidebar);
                int ix=selected?x-6:x,iy=selected?y-4:y;
                int iw=selected?card_w+12:card_w,ih=selected?thumb_h+8:thumb_h;
                uint32_t border=selected?rgb(255,255,255):rgb(38,42,52);
                if(idx>=g_video_count)continue;
                if(selected) { ix=x-11; iy=y-6; iw=card_w+22; ih=thumb_h+12; }
                draw_round_rect(fb,ix-5,iy-5,iw+10,ih+10,20,selected?rgb(45,49,58):rgb(38,42,52));
                draw_round_rect(fb,ix-3,iy-3,iw+6,ih+6,18,border);
                draw_round_rect(fb,ix,iy,iw,ih,16,rgb(24,26,32));
                {
                    const uint8_t *thumb=NULL;const uint32_t *texture=NULL;int tw=0,th=0;
                    if(g_thumb_mutex_ready)scePthreadMutexLock(&g_thumb_mutex);
                    thumb=g_videos[idx].thumb_pixels;tw=g_videos[idx].thumb_w;th=g_videos[idx].thumb_h; texture=g_videos[idx].thumb_texture;
                    if(g_thumb_mutex_ready)scePthreadMutexUnlock(&g_thumb_mutex);
                    if(texture) {
                        if(selected)draw_texture_bilinear(fb,ix+1,iy+1,iw-2,ih-2,texture,TV_CARD_WIDTH,TV_CARD_HEIGHT);
                        else draw_card_texture(fb,ix+(iw-TV_CARD_WIDTH)/2,iy+(ih-TV_CARD_HEIGHT)/2,texture);
                    } else if(thumb)draw_thumbnail_scaled(fb,ix+1,iy+1,iw-2,ih-2,thumb,tw,th);
                    else {
                        draw_round_rect(fb,ix+1,iy+1,iw-2,ih-2,15,rgb(24,26,32));
                        draw_play_mark(fb,x+card_w/2,y+thumb_h/2,rgb(255,0,51));
                    }
                }
                if(g_videos[idx].duration[0]||g_search_index==4) {
                    const char *badge_text=g_videos[idx].duration[0]?g_videos[idx].duration:"LIVE";
                    int len=(int)strlen(badge_text),bw=len*9+24;
                    int bx=ix+iw-bw-12,by=iy+ih-38;
                    if(strcmp(badge_text,"LIVE")==0) {
                        draw_pill(fb,bx,by,bw,28,rgb(255,0,51),rgb(255,0,51));
                    } else {
                        draw_translucent_round_rect(fb,bx,by,bw,28,14,rgb(0,0,0),210);
                        draw_round_rect(fb,bx,by,bw,1,1,rgb(38,42,52));
                    }
                    text(fb,bx+12,by+6,badge_text,1,rgb(255,255,255));
                }
                /* Channel monogram avatar anchors the two-line title block. */
                draw_circle(fb,x+19,y+thumb_h+44,19,rgb(38,42,52));
                draw_circle(fb,x+19,y+thumb_h+44,16,rgb(24,26,32));
                if(g_videos[idx].channel[0]) {
                    char channel_initial[2]={g_videos[idx].channel[0],0};
                    int initial_width=font_renderer_measure(channel_initial,24);
                    text(fb,x+19-initial_width/2,y+thumb_h+33,channel_initial,2,rgb(248,250,252));
                } else draw_circle(fb,x+19,y+thumb_h+44,5,rgb(255,0,51));
                text_clipped(fb,x+48,y+thumb_h+16,g_videos[idx].title_lines[0],2,
                             rgb(248,250,252),x+card_w);
                text_clipped(fb,x+48,y+thumb_h+44,g_videos[idx].title_lines[1],2,
                             rgb(248,250,252),x+card_w);
                if(g_videos[idx].channel[0]||g_videos[idx].views[0]||g_videos[idx].published_time[0])
                    draw_card_metadata(fb,x,y+thumb_h+76,&g_videos[idx],x+card_w);
            }
        }
    }
    if(g_search_overlay) {
        static const char *actions[]={"SPACE","BACKSPACE","SEARCH"};
        int kr,kc;
        text(fb,main_x,138,"Search YouTube",3,rgb(255,255,255));
        draw_pill(fb,main_x,202,TV_CARD_X2+TV_CARD_WIDTH-TV_CARD_X0,72,
                  rgb(24,26,32),rgb(38,42,52));
        draw_ellipsis(fb,main_x+24,225,g_search_text[0]?g_search_text:"Type to search",2,
                      rgb(248,250,252),TV_CARD_X2+TV_CARD_WIDTH-24);
        for(kr=0;kr<4;kr++) {
            int count=g_keyboard_row_lengths[kr],kw=88,gap=9,total=count*kw+(count-1)*gap;
            int start=main_x+(1412-total)/2;
            for(kc=0;kc<count;kc++) {
                int xx=start+kc*(kw+gap),yy=310+kr*76;
                int active=(g_keyboard_row==kr&&g_keyboard_col==kc);
                if(active)draw_round_rect(fb,xx-3,yy-3,kw+6,64,13,rgb(255,255,255));
                draw_round_rect(fb,xx,yy,kw,58,10,active?rgb(255,0,51):rgb(24,26,32));
                draw_round_rect(fb,xx,yy,kw,1,1,active?rgb(255,0,51):rgb(38,42,52));
                {char key[2]={g_keyboard_rows[kr][kc],0};int tw=font_renderer_measure(key,ui_font_size(2));text(fb,xx+(kw-tw)/2,yy+13,key,2,rgb(255,255,255));}
            }
        }
        {
            int widths[3]={190,230,190},xx=main_x+250;
            for(kc=0;kc<3;kc++) {
                int active=(g_keyboard_row==4&&g_keyboard_col==kc);
                draw_pill(fb,xx,626,widths[kc],58,active?rgb(255,0,51):rgb(24,26,32),rgb(38,42,52));
                text(fb,xx+18,642,actions[kc],1,rgb(248,250,252));
                xx+=widths[kc]+24;
            }
        }
    } else if(g_search_index==13) {
        const char *labels[6]={"Safe-Area Margins","Playback Debug HUD","Default Video Quality","YouTube Account","App Updates","About / Version"};
        const char *descriptions[6]={"Keep controls clear of TV overscan","Show player diagnostics while testing","Choose default playback resolution","Connect subscriptions with Google TV sign-in","Check and download verified PS4 updates","SmartTube PS4 native application"};
        char update_value[64];
        st_oauth_snapshot_t oauth;
        st_profile_snapshot_t profile;
        char profile_value[96]="SIGNED IN";
        char clean_profile_name[ST_PROFILE_NAME_CAP];
        const char *oauth_value;
        smarttube_oauth_snapshot(&oauth);
        smarttube_profile_snapshot(&profile);
        sanitize_display_text(clean_profile_name,sizeof(clean_profile_name),profile.channel_name);
        oauth_value=oauth.state==3?"SIGNED IN":(oauth.state==2?"ENTER CODE":(oauth.state==1?"SIGNING IN":"SETUP REQUIRED"));
        if(oauth.state==3 && profile.state==1) snprintf(profile_value,sizeof(profile_value),"LOADING PROFILE...");
        else if(oauth.state==3 && profile.state==2 && profile.channel_name[0])
            snprintf(profile_value,sizeof(profile_value),"SIGNED IN AS %.72s",clean_profile_name);
        else if(oauth.state==3 && profile.state<0) snprintf(profile_value,sizeof(profile_value),"SIGNED IN");
        const char *values[6];
        /* Populate the update label before exposing it through the values
           array.  The old order stored an uninitialized stack buffer pointer
           in values[4], making the Settings badge unreliable. */
        scePthreadMutexLock(&g_thumb_mutex);
        /* g_update_checking covers both metadata checks and downloads.
           update_value already contains the precise phase/progress text; do
           not mask PREPARING DOWNLOAD or DOWNLOADING with CHECKING. */
        snprintf(update_value,sizeof(update_value),"%s",g_update_value);
        scePthreadMutexUnlock(&g_thumb_mutex);
        values[0]=g_safe_area_enabled?"ON":"OFF";
        values[1]=g_show_debug_hud?"ON":"OFF";
        values[2]=g_default_quality==0?"AUTO":(g_default_quality==1?"1080p":(g_default_quality==2?"720p":"480p"));
        values[3]=oauth.state==3?profile_value:oauth_value;
        values[4]=update_value;
        values[5]=SMARTTUBE_APP_VERSION_TAG;
        int k;
        text(fb,main_x,132,"Settings",4,rgb(255,255,255));
        text(fb,main_x,190,"Tune the living-room experience",2,rgb(148,163,184));
        for(k=0;k<6;k++) {
            int yy=232+k*110;
            if(k==g_setting_selected) {
                draw_round_rect(fb,main_x-3,yy-3,1418,94,19,rgb(255,255,255));
                draw_round_rect(fb,main_x,yy,1412,88,16,rgb(24,26,32));
            }
            else {
                draw_round_rect(fb,main_x,yy,1412,88,16,rgb(24,26,32));
                draw_round_rect(fb,main_x,yy,1412,1,1,rgb(38,42,52));
                draw_round_rect(fb,main_x,yy+87,1412,1,1,rgb(38,42,52));
            }
            text_clipped(fb,main_x+22,yy+5,labels[k],4,
                         rgb(248,250,252),main_x+1412-350);
            text_clipped(fb,main_x+22,yy+50,descriptions[k],3,
                         rgb(148,163,184),main_x+1412-350);
            if(k==3 && profile.avatar_pixels && profile.avatar_width>0 && profile.avatar_height>0) {
                draw_circle(fb,main_x+1048,yy+44,23,rgb(255,255,255));
                draw_profile_avatar(fb,main_x+1048,yy+44,20,profile.avatar_pixels,
                                    profile.avatar_width,profile.avatar_height);
            }
            {
                uint32_t pill_fill=rgb(24,26,32),pill_border=rgb(55,62,75),pill_text=rgb(221,229,241);
                if((k==0 || k==1) && strcmp(values[k],"ON")==0) {
                    pill_fill=rgb(13,43,27);pill_border=rgb(34,197,94);pill_text=rgb(34,197,94);
                } else if(k==3 && strcmp(values[k],"SETUP REQUIRED")==0) {
                    pill_fill=rgb(62,46,24);pill_border=rgb(133,91,35);pill_text=rgb(245,158,11);
                }
                draw_pill(fb,main_x+1412-320,yy+22,300,44,pill_fill,pill_border);
                (void)draw_ellipsis(fb,main_x+1412-304,yy+31,values[k],2,pill_text,main_x+1412-34);
            }
        }
        if(g_setting_selected==3) {
            /* Dedicated activation banner sits between the last Settings row and
               the fixed controller legend; keep the code clear of the footer. */
            draw_round_rect(fb,main_x,876,1412,100,16,rgb(11,13,17));
            draw_round_rect(fb,main_x,876,1412,1,1,rgb(38,42,52));
            if(oauth.state==0) {
                text(fb,main_x+20,886,"Upload /data/SmartTubePS4/oauth.json via FTP.",2,rgb(148,163,184));
                text(fb,main_x+20,914,"USB auto-import: /mnt/usb0/oauth.json",2,rgb(148,163,184));
                text(fb,main_x+20,944,"Format: {\"client_id\":\"YOUR_CLIENT_ID\",\"client_secret\":\"YOUR_CLIENT_SECRET\"}",1,rgb(148,163,184));
            } else if(oauth.state==2) {
                text(fb,main_x+20,884,"OPEN GOOGLE DEVICE PAGE",2,rgb(148,163,184));
                text_clipped(fb,main_x+20,908,oauth.verification_url,2,rgb(148,163,184),main_x+1390);
                text(fb,main_x+20,940,"ENTER CODE:",2,rgb(255,190,120));
                text(fb,main_x+260,918,oauth.user_code,5,rgb(255,255,255));
                text(fb,main_x+261,918,oauth.user_code,5,rgb(255,255,255));
            } else if(oauth.state==3 && profile.state==2) {
                text(fb,main_x+20,896,"YOUTUBE ACCOUNT CONNECTED",2,rgb(132,238,180));
                text_clipped(fb,main_x+20,930,profile.channel_name,3,rgb(255,255,255),main_x+1390);
            } else {
                text_clipped(fb,main_x+20,914,oauth.message,2,rgb(148,163,184),main_x+1390);
            }
        } else if(g_setting_selected==4) {
            text_clipped(fb,main_x,928,"Press X to check for updates. Press X again to download an available update.",2,rgb(148,163,184),main_x+1412);
        }
    } else if(g_video_count==0) {
        if(g_search_index>=8&&g_search_index<=12)draw_empty_state(fb,1150,380,"Nothing here yet");
        else {
            draw_circle(fb,1150,410,70,rgb(24,26,32));
            draw_cloud(fb,1150,410,rgb(148,163,184));
            text(fb,950,520,"No videos found",3,rgb(255,255,255));
            text(fb,990,580,"Try another category",1,rgb(148,163,184));
        }
    }

    /* One shared controller legend, safely above the 44px bottom margin. */
    draw_round_rect(fb,main_x,982,TV_CARD_X2+TV_CARD_WIDTH-TV_CARD_X0,54,16,rgb(11,13,17));
    draw_round_rect(fb,main_x,982,TV_CARD_X2+TV_CARD_WIDTH-TV_CARD_X0,1,1,rgb(38,42,52));
    draw_circle(fb,main_x+34,1009,13,rgb(255,0,51));
    text(fb,main_x+28,1000,"X",1,rgb(255,255,255));
    text(fb,main_x+56,1000,"SELECT",1,rgb(148,163,184));
    draw_circle(fb,main_x+188,1009,13,rgb(148,163,184));
    text(fb,main_x+183,1000,"O",1,rgb(255,255,255));
    text(fb,main_x+210,1000,"BACK",1,rgb(148,163,184));
    fill(fb,main_x+326,1002,10,2,rgb(255,0,51));
    fill(fb,main_x+329,999,7,2,rgb(255,0,51));
    fill(fb,main_x+332,996,2,3,rgb(255,0,51));
    text(fb,main_x+348,1000,"SEARCH",1,rgb(148,163,184));
    /* OAuth instructions already live in the dedicated Settings banner.  Do not
       echo that same message into the controller footer where it crowds the legend. */
    {
        char status_snapshot[STATUS_CAPACITY];
        player_status_copy(status_snapshot,sizeof(status_snapshot));
        if(status_snapshot[0] && g_search_index!=13)
            text_clipped(fb,main_x+620,1000,status_snapshot,1,rgb(255,190,120),1760);
    }
}
static void render_native_player(void) {
    uint32_t *fb=g_frames[g_frame_index]; char line[160];
    if(!g_show_debug_hud){fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(8,12,20));text(fb,100,100,"SMARTTUBE PLAYER",3,rgb(255,255,255));text(fb,100,190,player_view_status(&g_native_player),2,rgb(245,220,140));text(fb,100,970,"CROSS PAUSE/RESUME     CIRCLE BACK",2,rgb(220,230,245));return;}
    fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(8,12,20));
    fill(fb,0,0,SCREEN_W,8,rgb(35,120,220));
    text(fb,90,72,"SMARTTUBE VIDEO PLAYER",3,rgb(255,255,255));
    fill(fb,90,150,1740,2,rgb(55,75,100));
    text(fb,100,210,"LIBSCEAVPLAYER MODULE STATUS",2,rgb(110,190,255));
    text(fb,100,285,player_view_status(&g_native_player),2,rgb(245,220,140));
    snprintf(line,sizeof(line),"MODULE ID: %u",g_native_player.module_id);
    text(fb,100,370,line,2,rgb(190,200,215));
    snprintf(line,sizeof(line),"PLAYER HANDLE: %016llX",(unsigned long long)g_native_player.handle);
    text(fb,100,425,line,2,rgb(190,200,215));
    snprintf(line,sizeof(line),"POSITION: %llu MS",(unsigned long long)player_view_current_time(&g_native_player));
    text(fb,100,480,line,2,rgb(190,200,215));
    snprintf(line,sizeof(line),"FILE OPEN: %u OK:%u RC:%d",__atomic_load_n(&g_native_player.file_open_calls,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.file_open_successes,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.file_open_last_return,__ATOMIC_ACQUIRE));
    text(fb,100,525,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"FILE CLOSE: %u RC:%d",__atomic_load_n(&g_native_player.file_close_calls,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.file_close_last_return,__ATOMIC_ACQUIRE));
    text(fb,100,555,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"SIZE CALLBACKS: %u LAST SIZE:%llu",__atomic_load_n(&g_native_player.file_size_calls,__ATOMIC_RELAXED),(unsigned long long)__atomic_load_n(&g_native_player.file_size_last_return,__ATOMIC_ACQUIRE));
    text(fb,100,585,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"READ CALLBACKS: %u RC:%d OFFSET:%llu WANT:%u",__atomic_load_n(&g_native_player.file_read_calls,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.file_read_last_return,__ATOMIC_ACQUIRE),(unsigned long long)__atomic_load_n(&g_native_player.file_read_last_offset,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.file_read_last_length,__ATOMIC_RELAXED));
    text(fb,100,615,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"ADD SOURCE RC:%d START RC:%s%d MODE:%s",g_native_player.add_source_error,g_native_player.start_called?"":"N/A ",g_native_player.start_called?g_native_player.start_error:0,g_native_player.direct_path_mode?"DIRECT /app0":"FILE CALLBACKS");
    text(fb,100,645,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"EVENTS:%u ERR:%u LAST:0x%X SRC:%d DATA:%llX READY:%s",__atomic_load_n(&g_native_player.event_count,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.event_error_count,__ATOMIC_RELAXED),(unsigned)__atomic_load_n(&g_native_player.event_last,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.event_source_last,__ATOMIC_RELAXED),(unsigned long long)__atomic_load_n(&g_native_player.event_data_last,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.event_ready,__ATOMIC_ACQUIRE)?"YES":"NO");
    text(fb,100,675,line,1,rgb(255,170,100));
    text(fb,100,695,"VIDEO OUTPUT: WAITING FOR FIRST DECODED FRAME",1,rgb(255,170,100));
    snprintf(line,sizeof(line),"VIDEO EX CALLS/FRAMES: %u / %u",g_native_player.video_ex_probe_calls,g_native_player.video_ex_probe_frames);
    text(fb,100,710,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"VIDEO CALLS/FRAMES: %u / %u SIZE:%ux%u",g_native_player.video_probe_calls,g_native_player.video_probe_frames,g_native_player.probe_width,g_native_player.probe_height);
    text(fb,100,740,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"VIDEO TS:%llu MS PITCH:%u PLANE CANDIDATE:%llu OUT RC:%d",(unsigned long long)g_native_player.probe_video_timestamp,g_native_player.probe_pitch,(unsigned long long)g_native_player.probe_video_plane_offset,g_native_player.video_output_error);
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
    snprintf(line,sizeof(line),"AUDIO CALLS/FRAMES: %u / %u",__atomic_load_n(&g_native_player.audio_probe_calls,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.audio_probe_frames,__ATOMIC_RELAXED));
    text(fb,100,860,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"AUDIO CHANNELS:%u RATE:%u HZ SIZE:%u BYTES",__atomic_load_n(&g_native_player.probe_audio_channels,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.probe_audio_sample_rate,__ATOMIC_RELAXED),__atomic_load_n(&g_native_player.probe_audio_size,__ATOMIC_ACQUIRE));
    text(fb,100,890,line,1,rgb(190,200,215));
    snprintf(line,sizeof(line),"AUDIO OUT RC:%d GRAINS:%u",__atomic_load_n(&g_native_player.audio_error,__ATOMIC_ACQUIRE),__atomic_load_n(&g_native_player.audio_output_frames,__ATOMIC_RELAXED));
    text(fb,100,915,line,1,rgb(190,200,215));
    fill(fb,90,940,1740,2,rgb(55,75,100));
    text(fb,100,970,"X PAUSE/RESUME",1,rgb(220,230,245));
    text(fb,520,970,"TRIANGLE SEARCH",1,rgb(220,230,245));
    text(fb,1120,970,"L1 R1 SEEK",1,rgb(220,230,245));
    text(fb,1500,970,"O BACK",1,rgb(220,230,245));
}

int main(int argc,char **argv) {
    int running=1, retry_pad=0, startup_frame_logged=0;
    uint32_t prev=0;
    (void)argc; (void)argv;
    setvbuf(stdout,NULL,_IONBF,0);
    startup_diag_open();
    startup_diag("PROCESS_START", 0);
    smarttube_boot_log("[BOOT] process start version=%s",SMARTTUBE_APP_VERSION);
    init_user();
    init_controller();
    {
        int32_t rc = scePthreadMutexInit(&g_network_mutex,NULL,"stb_http");
        startup_diag("NETWORK_MUTEX_INIT", rc);
        if(rc!=0) { shutdown_controller(); startup_diag_close(); return 1; }
    }
    g_network_mutex_ready=1;
    smarttube_boot_log("[BOOT] restoring OAuth state");
    {
        int32_t oauth_rc = smarttube_oauth_restore();
        startup_diag("OAUTH_RESTORE", oauth_rc);
    }
    smarttube_boot_log("[BOOT] OAuth restore complete");
    {
        int32_t rc = font_renderer_init("/app0/assets/Roboto.ttf");
        startup_diag("FONT_INIT", rc);
        if(rc!=0) {
            fprintf(stderr,"Unable to load bundled Roboto font from /app0/assets/Roboto.ttf\n");
            shutdown_controller();
            (void)scePthreadMutexDestroy(&g_network_mutex);
            g_network_mutex_ready=0;
            startup_diag_close();
            return 2;
        }
    }
    {
        int32_t rc = init_video();
        startup_diag("VIDEO_INIT", rc);
        if(rc!=0) {
            font_renderer_shutdown(); shutdown_controller(); shutdown_video();
            (void)scePthreadMutexDestroy(&g_network_mutex); g_network_mutex_ready=0;
            startup_diag_close();
            return 1;
        }
    }
    startup_diag("PRE_FEED", 0);
    fetch_feed();
    startup_diag("PRE_MAIN_LOOP", 0);
    while(running) {
        OrbisPadData d;
        uint32_t buttons=0, pressed, nav_pressed;
        memset(&d,0,sizeof(d));
        if(__atomic_load_n(&g_native_player.visible,__ATOMIC_ACQUIRE)) {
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
        if(!__atomic_load_n(&g_native_player.visible,__ATOMIC_ACQUIRE) && g_pad_handle<0 && (++retry_pad%60)==0)
            init_controller();
        pressed=buttons&~prev;
        nav_pressed=navigation_events(buttons,prev);

        if(__atomic_load_n(&g_native_player.visible,__ATOMIC_ACQUIRE)) {
            if(pressed&ORBIS_PAD_BUTTON_CIRCLE) player_view_stop(&g_native_player);
            else if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) player_view_stop(&g_native_player);
            else if(pressed&ORBIS_PAD_BUTTON_CROSS) (void)player_view_toggle_pause(&g_native_player);
            else if(nav_pressed&ORBIS_PAD_BUTTON_LEFT) (void)player_view_seek(&g_native_player,-10000);
            else if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT) (void)player_view_seek(&g_native_player,10000);
            else if(nav_pressed&ORBIS_PAD_BUTTON_UP) (void)player_view_seek(&g_native_player,30000);
            else if(nav_pressed&ORBIS_PAD_BUTTON_DOWN) (void)player_view_seek(&g_native_player,-30000);
            else if(pressed&ORBIS_PAD_BUTTON_L1) (void)player_view_seek(&g_native_player,-10000);
            else if(pressed&ORBIS_PAD_BUTTON_R1) (void)player_view_seek(&g_native_player,10000);
            if(__atomic_load_n(&g_native_player.visible,__ATOMIC_ACQUIRE)) {
                if(!player_view_render_video(&g_native_player,g_frames[g_frame_index],SCREEN_W,SCREEN_H))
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
                    if(g_search_index==13){g_selected=g_scroll=0;}
                    else fetch_feed();
                }
            }
        } else if(!g_search_overlay && g_search_index==13) {
            if(nav_pressed&ORBIS_PAD_BUTTON_UP) g_setting_selected=(g_setting_selected+5)%6;
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN) g_setting_selected=(g_setting_selected+1)%6;
            if(pressed&ORBIS_PAD_BUTTON_CROSS) {
                if(g_setting_selected==0)g_safe_area_enabled=!g_safe_area_enabled;
                else if(g_setting_selected==1)g_show_debug_hud=!g_show_debug_hud;
                else if(g_setting_selected==2)g_default_quality=(g_default_quality+1)%4;
                else if(g_setting_selected==3) {
                    (void)smarttube_oauth_start();
                    { st_oauth_snapshot_t oauth; smarttube_oauth_snapshot(&oauth);
                      player_status_setf("%s",oauth.message); }
                }
                else if(g_setting_selected==4) {
                    int download_ready;
                    scePthreadMutexLock(&g_thumb_mutex);
                    download_ready=g_update_download_ready;
                    scePthreadMutexUnlock(&g_thumb_mutex);
                    if(download_ready) start_update_download();
                    else start_update_check();
                }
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
            /* Square is intentionally not a local-media test shortcut. */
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
        if(!g_profile_started) {
            st_oauth_snapshot_t profile_oauth;
            smarttube_oauth_snapshot(&profile_oauth);
            if(profile_oauth.state==3) {
                smarttube_boot_log("[PROFILE] signed-in state detected; starting channel lookup");
                (void)smarttube_profile_start();
                g_profile_started=1;
            }
        }
        thumbnail_queue_visible();
        g_scroll=(g_selected/6)*6;
        render();
        {
            int32_t flip_rc = sceVideoOutSubmitFlip(g_video_handle,g_frame_index,ORBIS_VIDEO_OUT_FLIP_VSYNC,g_flip_arg++);
            if (!startup_frame_logged) {
                startup_diag("FIRST_FRAME_SUBMITTED", flip_rc);
                startup_frame_logged=1;
            }
        }
        g_frame_index=(g_frame_index+1)%FRAME_BUFFER_COUNT;
        prev=buttons;
        sceKernelUsleep(FRAME_INTERVAL_US);
    }
    if(g_playback_thread_started) { (void)scePthreadJoin(g_playback_thread,NULL); g_playback_thread_started=0; }
    player_view_stop(&g_native_player);
    shutdown_controller();
    if(g_update_thread_started) { (void)scePthreadJoin(g_update_thread,NULL); g_update_thread_started=0; }
    thumbnail_worker_stop();
    smarttube_boot_log("[SHUTDOWN] stopping profile worker");
    smarttube_profile_shutdown();
    smarttube_oauth_shutdown();
    smarttube_http_transport_shutdown();
    if(g_network_mutex_ready) { (void)scePthreadMutexDestroy(&g_network_mutex); g_network_mutex_ready=0; }
    shutdown_video();
    font_renderer_shutdown();
    startup_diag("CLEAN_EXIT", 0);
    startup_diag_close();
    return 0;
}
