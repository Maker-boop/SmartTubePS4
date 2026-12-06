/* SmartTubePS4 native UI and feed client. */
#include <sys/types.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <orbis/Pad.h>
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <orbis/libkernel.h>

#include "feed.h"
#include "ps4_http_transport.h"
#include "thumbnail_decode.h"
#include "thumbnail_worker.h"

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

typedef struct { char id[32]; char title[TITLE_CAPACITY]; char channel[INNERTUBE_CHANNEL_CAP]; char views[INNERTUBE_STAT_CAP]; char duration[INNERTUBE_DURATION_CAP]; char thumbnail_url[INNERTUBE_THUMBNAIL_CAP]; uint8_t *thumbnail_pixels; int thumbnail_width, thumbnail_height; } VideoItem;
static VideoItem g_videos[MAX_VIDEOS];
static innertube_result_t g_results;
static feed_diag_t g_diag;
static int g_video_count, g_selected, g_scroll, g_search_index;
static int g_pad_handle = -1;
static int g_sidebar_selected;
static int g_focus_sidebar;
static int g_pad_initialized;
static char g_status[STATUS_CAPACITY] = "STARTING";
/* Screen 0 is a real search: browseId FEtrending is a hard 400 on ANDROID_VR. */
static const char *g_searches[] = {"trending music", "music", "gaming", "science", "news"};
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
    snprintf(v->id,sizeof(v->id),"%s",item->video_id);
    snprintf(v->title,sizeof(v->title),"%s",item->title[0]?item->title:"YOUTUBE VIDEO");
    snprintf(v->channel,sizeof(v->channel),"%s",item->channel);
    snprintf(v->views,sizeof(v->views),"%s",item->view_count);
    snprintf(v->duration,sizeof(v->duration),"%s",item->duration);
    snprintf(v->thumbnail_url,sizeof(v->thumbnail_url),"%s",item->thumbnail_url);
    return 1;
}
static void fetch_feed(void) {
    int32_t i;
    thumbnail_worker_begin_generation();
    for (i = 0; i < g_video_count; ++i) {
        if (g_videos[i].thumbnail_pixels) smarttube_thumbnail_free(g_videos[i].thumbnail_pixels);
    }
    memset(g_videos, 0, sizeof(g_videos));
    g_video_count=g_selected=g_scroll=0;
    g_status[0]='\0';
    (void)feed_fetch_search(smarttube_http_transport(), g_searches[g_search_index], &g_results, &g_diag);
    for (i=0;i<g_results.count&&g_video_count<MAX_VIDEOS;++i)
        (void)add_video(&g_results.items[i]);
    for (i=0;i<g_video_count;++i)
        (void)thumbnail_worker_submit(g_videos[i].id, g_videos[i].thumbnail_url);
    /* One line naming the first failing stage (SSL_INIT / HTTP_INIT / NET_CONN /
       HTTP_STATUS=<code> / BYTES=<n> / PARSED=0) plus the host attempted. */
    (void)feed_format_status(&g_diag, g_status, sizeof(g_status));
}

/* Compact 5x7 font glyphs: digits, letters, and the punctuation the status
   line needs (= _ > < : / . ? -). Column-major, bit 0 is the top row. */
static const uint8_t font[44][5]={{62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},{24,20,18,127,16},{39,69,69,69,57},{62,73,73,73,50},{1,113,9,5,3},{54,73,73,73,54},{38,73,73,73,62},{126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},{7,8,112,8,7},{97,81,73,69,67},{0,54,54,0,0},{32,16,8,4,2},{0,96,96,0,0},{2,1,81,9,6},{20,20,20,20,20},{64,64,64,64,64},{0,0,17,10,4},{4,10,17,0,0}};
static uint32_t rgb(int r,int g,int b){return OPAQUE|((uint32_t)r<<16)|((uint32_t)g<<8)|(uint32_t)b;}
static void pixel(uint32_t *fb,int x,int y,uint32_t c){if(x>=0&&y>=0&&x<SCREEN_W&&y<SCREEN_H)fb[(size_t)y*SCREEN_W+x]=c;}
static void fill(uint32_t *fb,int x,int y,int w,int h,uint32_t c){int a,b;for(b=y;b<y+h;b++)for(a=x;a<x+w;a++)pixel(fb,a,b,c);}
static void text(uint32_t *fb,int x,int y,const char *s,int scale,uint32_t c){for(;*s;s++,x+=6*scale){int k=-1,a,b;unsigned char ch=(unsigned char)*s;if(ch>='0'&&ch<='9')k=ch-'0';else if(ch>='A'&&ch<='Z')k=10+ch-'A';else if(ch>='a'&&ch<='z')k=10+ch-'a';else if(ch==':')k=36;else if(ch=='/')k=37;else if(ch=='.')k=38;else if(ch=='?')k=39;else if(ch=='=')k=40;else if(ch=='_')k=41;else if(ch=='>')k=42;else if(ch=='<')k=43;if(ch=='-'){fill(fb,x,y+3*scale,4*scale,scale,c);continue;}if(k<0)continue;for(a=0;a<5;a++)for(b=0;b<7;b++)if(font[k][a]&(1u<<b))fill(fb,x+a*scale,y+b*scale,scale,scale,c);}}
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

static void draw_thumbnail(uint32_t *fb, int x, int y, int w, int h,
                            const uint8_t *rgba, int source_w, int source_h) {
    int dx, dy;
    if (!fb || !rgba || source_w <= 0 || source_h <= 0) return;
    for (dy = 0; dy < h; ++dy) {
        int sy = (dy * source_h) / h;
        for (dx = 0; dx < w; ++dx) {
            int sx = (dx * source_w) / w;
            const uint8_t *p = rgba + ((size_t)sy * (size_t)source_w + (size_t)sx) * 4u;
            pixel(fb, x + dx, y + dy, OPAQUE | ((uint32_t)p[0] << 16) |
                  ((uint32_t)p[1] << 8) | (uint32_t)p[2]);
        }
    }
}

static void render(void) {
    uint32_t *fb=g_frames[g_frame_index];
    int row,col,first;
    if(!fb)return;
    fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(12,14,19));
    fill(fb,0,0,236,SCREEN_H,rgb(18,20,26));
    fill(fb,0,0,236,5,rgb(218,48,62));
    text(fb,28,34,"SMARTTUBE",3,rgb(248,248,250));
    text(fb,30,78,"PS4",1,rgb(218,78,88));
    fill(fb,24,116,188,1,rgb(47,50,59));
    {
        static const char *nav[]={"HOME","SEARCH","MUSIC","LIBRARY","SETTINGS"};
        int n;
        for(n=0;n<5;n++) {
            int y=150+n*62;
            if(g_focus_sidebar && n==g_sidebar_selected) {
                fill(fb,16,y,204,48,rgb(39,31,36));
                fill(fb,16,y,4,48,rgb(226,57,72));
            }
            text(fb,40,y+15,nav[n],2,n==g_sidebar_selected?rgb(250,230,232):rgb(153,160,172));
        }
    }
    fill(fb,24,950,188,1,rgb(47,50,59));
    text(fb,28,974,"OPTIONS EXIT",1,rgb(121,129,143));

    text(fb,278,34,"HOME",3,rgb(248,248,250));
    text(fb,280,82,"PICK UP SOMETHING GOOD",2,rgb(218,78,88));
    fill(fb,278,122,1588,1,rgb(43,47,56));
    text(fb,280,151,"TRENDING FOR YOU",2,rgb(239,241,245));
    text(fb,1690,158,"YOUTUBE",1,rgb(116,125,140));

    first=(g_selected/6)*6;
    for(row=0;row<2;row++) for(col=0;col<3;col++) {
        int slot=row*3+col, idx=first+slot;
        int x=280+col*528, y=198+row*352;
        int selected=(idx==g_selected && !g_focus_sidebar);
        char ordinal[8];
        if(idx>=g_video_count) continue;
        fill(fb,x,y,496,340,selected?rgb(31,32,42):rgb(25,28,36));
        /* A complete outline makes focus readable from couch distance. */
        {
            uint32_t edge=selected?rgb(231,67,82):rgb(48,53,64);
            int thickness=selected?4:2;
            fill(fb,x,y,496,thickness,edge);
            fill(fb,x,y+340-thickness,496,thickness,edge);
            fill(fb,x,y,thickness,340,edge);
            fill(fb,x+496-thickness,y,thickness,340,edge);
        }

        /* Draw decoded YouTube artwork directly into the framebuffer. The
           JPEG download/decode runs on the worker, never in this render loop. */
        if (g_videos[idx].thumbnail_pixels) {
            draw_thumbnail(fb, x+28, y+18, 440, 248,
                           g_videos[idx].thumbnail_pixels,
                           g_videos[idx].thumbnail_width,
                           g_videos[idx].thumbnail_height);
        } else {
            fill(fb,x+28,y+18,440,248,rgb(31,35,44));
            fill(fb,x+28,y+18,440,2,rgb(49,54,65));
            fill(fb,x+28,y+264,440,2,rgb(49,54,65));
            fill(fb,x+28,y+18,3,248,rgb(95,49,59));
            fill(fb,x+465,y+18,3,248,rgb(95,49,59));
            draw_play_mark(fb,x+248,y+142,rgb(218,78,88));
        }
        snprintf(ordinal,sizeof(ordinal),"%02d",idx+1);
        fill(fb,x+40,y+30,46,30,selected?rgb(196,43,58):rgb(18,21,28));
        text(fb,x+48,y+37,ordinal,1,selected?rgb(255,255,255):rgb(174,182,195));
        if(g_videos[idx].duration[0]) {
            int duration_len=(int)strlen(g_videos[idx].duration);
            int badge_w=duration_len*6+18;
            fill(fb,x+458-badge_w,y+236,badge_w,22,rgb(12,14,19));
            text(fb,x+467-badge_w,y+243,g_videos[idx].duration,1,rgb(245,246,248));
        }

        draw_wrapped(fb,x+28,y+276,g_videos[idx].title,32,2,2,selected?rgb(250,250,252):rgb(222,225,231));
        if(g_videos[idx].channel[0])
            draw_wrapped(fb,x+28,y+326,g_videos[idx].channel,48,1,1,rgb(137,146,160));

    }
    if(g_video_count==0) {
        text(fb,306,260,"NO VIDEOS FOUND",3,rgb(237,239,243));
        text(fb,308,312,"TRY ANOTHER SEARCH",2,rgb(153,162,176));
        if(g_status[0]) draw_wrapped(fb,308,366,g_status,70,1,1,rgb(125,135,151));
    }
    fill(fb,268,930,1600,1,rgb(43,47,56));
    text(fb,280,956,"DPAD / STICK  MOVE",1,rgb(144,153,168));
    text(fb,510,956,"X  SELECT",1,rgb(144,153,168));
    text(fb,670,956,"O  BACK",1,rgb(144,153,168));
    text(fb,820,956,"TRIANGLE  SEARCH",1,rgb(144,153,168));
    text(fb,1090,956,"L1 / R1  CATEGORIES",1,rgb(144,153,168));
    {
        char page[24];
        snprintf(page,sizeof(page),"%d / %d",g_video_count?g_selected+1:0,g_video_count);
        text(fb,1784,956,page,1,rgb(144,153,168));
    }
}
int main(int argc,char **argv) {
    int running=1, retry_pad=0;
    uint32_t prev=0;
    (void)argc; (void)argv;
    setvbuf(stdout,NULL,_IONBF,0);
    init_user();
    init_controller();
    if(init_video()!=0) { shutdown_controller(); shutdown_video(); return 1; }
    if (thumbnail_worker_init() != 0) {
        snprintf(g_status, sizeof(g_status), "THUMBNAIL WORKER UNAVAILABLE");
    }
    fetch_feed();
    while(running) {
        OrbisPadData d;
        uint32_t buttons=0, pressed, nav_pressed;
        memset(&d,0,sizeof(d));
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
        if(g_pad_handle<0 && (++retry_pad%60)==0) init_controller();
        pressed=buttons&~prev;
        nav_pressed=navigation_events(buttons,prev);

        if(pressed&ORBIS_PAD_BUTTON_OPTIONS) running=0;

        if(g_focus_sidebar) {
            if(nav_pressed&ORBIS_PAD_BUTTON_UP)
                g_sidebar_selected=(g_sidebar_selected+4)%5;
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN)
                g_sidebar_selected=(g_sidebar_selected+1)%5;
            if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT) g_focus_sidebar=0;
            if(pressed&ORBIS_PAD_BUTTON_CROSS) {
                switch(g_sidebar_selected) {
                    case 0: g_focus_sidebar=0; break;
                    case 1:
                        g_search_index=(g_search_index+1)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
                        fetch_feed(); g_focus_sidebar=0; break;
                    case 2:
                        g_search_index=0; fetch_feed(); g_focus_sidebar=0; break;
                    case 3:
                        snprintf(g_status,sizeof(g_status),"LIBRARY IS NOT IMPLEMENTED YET"); break;
                    default:
                        snprintf(g_status,sizeof(g_status),"SETTINGS ARE NOT IMPLEMENTED YET"); break;
                }
            }
        } else {
            if((nav_pressed&ORBIS_PAD_BUTTON_LEFT) && g_selected%3==0) {
                g_focus_sidebar=1;
                g_sidebar_selected=0;
            } else if(nav_pressed&ORBIS_PAD_BUTTON_LEFT && g_selected>0) --g_selected;
            if(nav_pressed&ORBIS_PAD_BUTTON_RIGHT && g_selected%3<2 && g_selected+1<g_video_count) ++g_selected;
            if(nav_pressed&ORBIS_PAD_BUTTON_UP && g_selected>=3) g_selected-=3;
            if(nav_pressed&ORBIS_PAD_BUTTON_DOWN && g_selected+3<g_video_count) g_selected+=3;
            if(pressed&ORBIS_PAD_BUTTON_CROSS)
                snprintf(g_status,sizeof(g_status),"NATIVE VIDEO PLAYER IS NOT AVAILABLE");
        }

        if(pressed&ORBIS_PAD_BUTTON_CIRCLE) {
            g_focus_sidebar=0;
            g_sidebar_selected=0;
        }
        if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) {
            g_search_index=(g_search_index+1)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
            fetch_feed();
            g_focus_sidebar=0;
        }
        if(pressed&ORBIS_PAD_BUTTON_L1) {
            g_search_index=(g_search_index+4)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
            fetch_feed();
        }
        if(pressed&ORBIS_PAD_BUTTON_R1) {
            g_search_index=(g_search_index+1)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));
            fetch_feed();
        }
        {
            thumbnail_image_t image;
            if (thumbnail_worker_poll(&image)) {
                int i, stored = 0;
                for (i = 0; i < g_video_count; ++i) {
                    if (strcmp(g_videos[i].id, image.video_id) == 0 &&
                        !g_videos[i].thumbnail_pixels) {
                        g_videos[i].thumbnail_pixels = image.pixels;
                        g_videos[i].thumbnail_width = image.width;
                        g_videos[i].thumbnail_height = image.height;
                        stored = 1;
                        break;
                    }
                }
                if (!stored && image.pixels) smarttube_thumbnail_free(image.pixels);
            }
        }
        g_scroll=(g_selected/6)*6;
        render();
        (void)sceVideoOutSubmitFlip(g_video_handle,g_frame_index,ORBIS_VIDEO_OUT_FLIP_VSYNC,g_flip_arg++);
        g_frame_index=(g_frame_index+1)%FRAME_BUFFER_COUNT;
        prev=buttons;
        sceKernelUsleep(FRAME_INTERVAL_US);
    }
    shutdown_controller();
    thumbnail_worker_shutdown();
    {
        int i;
        for (i = 0; i < g_video_count; ++i)
            if (g_videos[i].thumbnail_pixels) smarttube_thumbnail_free(g_videos[i].thumbnail_pixels);
    }
    smarttube_http_transport_shutdown();
    shutdown_video();
    return 0;
}
