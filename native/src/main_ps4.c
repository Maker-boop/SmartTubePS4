/* SmartTubePS4 native UI and feed client. */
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

#include "feed.h"
#include "ps4_http_transport.h"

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

typedef struct { char id[32]; char title[TITLE_CAPACITY]; } VideoItem;
static VideoItem g_videos[MAX_VIDEOS];
static innertube_result_t g_results;
static feed_diag_t g_diag;
static int g_video_count, g_selected, g_scroll, g_search_index;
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

static void init_user(void) {
    OrbisUserServiceInitializeParams p;
    memset(&p, 0, sizeof(p)); p.priority = 0x2BC;
    (void)sceUserServiceInitialize(&p);
    if (sceUserServiceGetInitialUser(&g_user_id) != 0 || g_user_id < 0) g_user_id = -1;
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

static int add_video(const char *id, const char *title) {
    VideoItem *v;
    if (!id||!*id||strlen(id)>=sizeof(g_videos[0].id)||g_video_count>=MAX_VIDEOS) return 0;
    v=&g_videos[g_video_count++]; snprintf(v->id,sizeof(v->id),"%s",id);
    snprintf(v->title,sizeof(v->title),"%s",title&&*title?title:"YOUTUBE VIDEO"); return 1;
}
static void fetch_feed(void) {
    int32_t i;
    g_video_count=g_selected=g_scroll=0;
    g_status[0]='\0';
    (void)feed_fetch_search(smarttube_http_transport(), g_searches[g_search_index], &g_results, &g_diag);
    for (i=0;i<g_results.count&&g_video_count<MAX_VIDEOS;++i)
        (void)add_video(g_results.items[i].video_id, g_results.items[i].title);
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
static void render(void){uint32_t *fb=g_frames[g_frame_index];int row;if(!fb)return;fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(10,12,18));
    /* Header block sits 60px lower than v2.9 so the system overlay cannot cover it. */
    fill(fb,64,174,1792,5,rgb(240,40,64));text(fb,84,212,"SMARTTUBE PS4",7,rgb(248,249,252));text(fb,86,284,g_searches[g_search_index],3,rgb(255,75,92));
    fill(fb,80,330,1760,66,rgb(28,32,42));fill(fb,80,330,8,66,rgb(240,40,64));text(fb,112,351,g_status,3,rgb(220,226,238));
    fill(fb,80,410,1760,550,rgb(19,22,30));text(fb,112,437,"VIDEOS",3,rgb(130,145,170));
    for(row=0;row<VISIBLE_ROWS;row++){int i=g_scroll+row,y=485+row*58;if(i>=g_video_count)break;if(i==g_selected)fill(fb,104,y-10,1710,50,rgb(48,34,42));text(fb,128,y,g_videos[i].title,2,i==g_selected?rgb(255,255,255):rgb(196,203,216));}
    if(!g_video_count){char msg[STATUS_CAPACITY+32];snprintf(msg,sizeof(msg),"NO VIDEOS - %s",g_status);text(fb,128,507,msg,2,rgb(190,198,210));}
    fill(fb,80,970,1760,55,rgb(22,26,35));text(fb,104,988,"UP DOWN SCROLL",2,rgb(150,164,188));text(fb,560,988,"TRIANGLE SEARCH",2,rgb(150,164,188));text(fb,1480,988,"OPTIONS EXIT",2,rgb(150,164,188));
}
int main(int argc,char **argv){int running=1;uint32_t prev=0;(void)argc;(void)argv;setvbuf(stdout,NULL,_IONBF,0);init_user();if(init_video()!=0){shutdown_video();return 1;}if(g_user_id>=0)(void)scePadInit();if(smarttube_http_transport_init()==0)fetch_feed();
    while(running){OrbisPadData d;uint32_t buttons=0,pressed;memset(&d,0,sizeof(d));if(g_user_id>=0&&scePadReadState(0,&d)==0)buttons=d.buttons;pressed=buttons&~prev;
        if(pressed&ORBIS_PAD_BUTTON_OPTIONS)running=0;
        if(pressed&ORBIS_PAD_BUTTON_UP&&g_selected>0)--g_selected;
        if(pressed&ORBIS_PAD_BUTTON_DOWN&&g_selected+1<g_video_count)++g_selected;
        if(g_selected<g_scroll)g_scroll=g_selected;
        if(g_selected>=g_scroll+VISIBLE_ROWS)g_scroll=g_selected-VISIBLE_ROWS+1;
        if(pressed&ORBIS_PAD_BUTTON_TRIANGLE){g_search_index=(g_search_index+1)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));if(smarttube_http_transport_ready())fetch_feed();}
        render();(void)sceVideoOutSubmitFlip(g_video_handle,g_frame_index,ORBIS_VIDEO_OUT_FLIP_VSYNC,g_flip_arg++);g_frame_index=(g_frame_index+1)%FRAME_BUFFER_COUNT;prev=buttons;sceKernelUsleep(FRAME_INTERVAL_US);}
    smarttube_http_transport_shutdown();shutdown_video();return 0;}
