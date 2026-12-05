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
                                           const char *url, uint64_t contentLength);
extern int32_t sceHttpDeleteRequest(int32_t requestId);
extern int32_t sceHttpAddRequestHeader(int32_t requestId, const char *name,
                                       const char *value, uint32_t mode);
extern int32_t sceHttpSendRequest(int32_t requestId, const void *postData, size_t size);
extern int32_t sceHttpGetStatusCode(int32_t requestId, int32_t *statusCode);
extern int32_t sceHttpReadData(int32_t requestId, void *data, uint32_t size);
extern int32_t sceHttpsDisableOption(int32_t id, uint32_t flags);

#define SCREEN_W 1920
#define SCREEN_H 1080
#define FRAME_BUFFER_COUNT 3
#define FRAME_BUFFER_ALIGN 0x200000
#define FRAME_INTERVAL_US 16000
#define OPAQUE 0x80000000u
#define ORBIS_METHOD_GET 0
#define ORBIS_METHOD_POST 1
#define ORBIS_HTTP_VERSION_1_1 2
#define ORBIS_HTTPS_FLAG_SERVER_VERIFY 0x00000001u
#define NET_POOL_SIZE (16 * 1024)
#define HTTP_POOL_SIZE (1024 * 1024)
#define SSL_POOL_SIZE (1024 * 1024)
#define RESPONSE_CAPACITY (1024 * 1024)
#define MAX_VIDEOS 24
#define TITLE_CAPACITY 96
#define STATUS_CAPACITY 160
#define VISIBLE_ROWS 8
#define VIDEO_PIXEL_FORMAT 0x80000000u
#define VIDEO_TILING_LINEAR 1
#define VIDEO_ASPECT_RATIO_16_9 0

typedef struct { char id[32]; char title[TITLE_CAPACITY]; } VideoItem;
static VideoItem g_videos[MAX_VIDEOS];
static int g_video_count, g_selected, g_scroll, g_search_index;
static char g_status[STATUS_CAPACITY] = "STARTING";
static int g_net_ready, g_ssl_id = -1, g_http_id = -1;
static const char *g_searches[] = {"TRENDING", "MUSIC", "GAMING", "SCIENCE", "NEWS"};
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
static int init_http(void) {
    int32_t rc;
    sceNetInit(); sceNetPoolCreate("SmartTubePS4", NET_POOL_SIZE, 0); g_net_ready = 1;
    rc = sceSslInit(SSL_POOL_SIZE);
    if (rc < 0) { snprintf(g_status, sizeof(g_status), "SSL_INIT=%d", (int)rc); sceNetTerm(); g_net_ready = 0; return -1; }
    g_ssl_id = rc;
    rc = sceHttpInit(0, g_ssl_id, HTTP_POOL_SIZE);
    if (rc < 0) { snprintf(g_status, sizeof(g_status), "HTTP_INIT=%d", (int)rc); sceSslTerm(); g_ssl_id = -1; sceNetTerm(); g_net_ready = 0; return -1; }
    g_http_id = rc;
    (void)sceHttpsDisableOption(g_http_id, ORBIS_HTTPS_FLAG_SERVER_VERIFY);
    return 0;
}
static void shutdown_http(void) {
    if (g_http_id >= 0) { (void)sceHttpTerm(g_http_id); g_http_id = -1; }
    if (g_ssl_id >= 0) { (void)sceSslTerm(); g_ssl_id = -1; }
    if (g_net_ready) { (void)sceNetTerm(); g_net_ready = 0; }
}
/* Returns HTTP status, -1 on API/transport failure, -2 if response is full. */
static int http_request(const char *url, const char *method, const char *body,
                        char *response, size_t capacity, size_t *bytes) {
    int32_t t=-1, c=-1, r=-1, code=0; int result=-1;
    size_t used=0; int post=!strcmp(method,"POST");
    *bytes=0;
    if (g_http_id < 0 || capacity < 2) return -1;
    response[0]='\0';
    t=sceHttpCreateTemplate(g_http_id,"Mozilla/5.0 (PlayStation 4; SmartTubePS4)",ORBIS_HTTP_VERSION_1_1,1);
    if (t<0) goto done;
    c=sceHttpCreateConnectionWithURL(t,url,1); if (c<0) goto done;
    r=sceHttpCreateRequestWithURL(c,post?ORBIS_METHOD_POST:ORBIS_METHOD_GET,url,post&&body?(uint64_t)strlen(body):0);
    if (r<0) goto done;
    (void)sceHttpAddRequestHeader(r,"Accept","application/json",0);
    if (post) (void)sceHttpAddRequestHeader(r,"Content-Type","application/json",0);
    if (sceHttpSendRequest(r,body,post&&body?strlen(body):0)<0) goto done;
    if (sceHttpGetStatusCode(r,&code)<0) goto done;
    for (;;) {
        int32_t n;
        if (used+1>=capacity) { result=-2; goto done; }
        n=sceHttpReadData(r,response+used,(uint32_t)(capacity-used-1));
        if (n<=0) break;
        used+=(size_t)n;
    }
    response[used]='\0'; *bytes=used; result=(int)code;
done:
    if (r>=0) (void)sceHttpDeleteRequest(r);
    if (c>=0) (void)sceHttpDeleteConnection(c);
    if (t>=0) (void)sceHttpDeleteTemplate(t);
    return result;
}
static const char *find_string(const char *p, const char *key) {
    p=strstr(p,key); if (!p) return NULL; p+=strlen(key);
    while (*p==' '||*p=='\t'||*p==':') ++p;
    return *p=='"'?p+1:NULL;
}
static void copy_json(const char *p, char *out, size_t cap) {
    size_t n=0; if (!cap) return;
    while (*p && *p!='"' && n+1<cap) {
        if (*p=='\\'&&p[1]) { ++p; out[n++]=(*p=='n'||*p=='r'||*p=='t')?' ':*p++; }
        else out[n++]=*p++;
    }
    out[n]='\0';
}
static int add_video(const char *id, const char *title) {
    VideoItem *v;
    if (!id||!*id||strlen(id)>=sizeof(g_videos[0].id)||g_video_count>=MAX_VIDEOS) return 0;
    v=&g_videos[g_video_count++]; snprintf(v->id,sizeof(v->id),"%s",id);
    snprintf(v->title,sizeof(v->title),"%s",title&&*title?title:"YOUTUBE VIDEO"); return 1;
}
static int parse_innertube(const char *json) {
    const char *p=json; int before=g_video_count;
    while ((p=strstr(p,"\"videoId\"")) && g_video_count<MAX_VIDEOS) {
        char id[32], title[TITLE_CAPACITY]=""; const char *iv=find_string(p,"\"videoId\"");
        const char *end, *tk, *tv;
        if (!iv) { p+=9; continue; }
        copy_json(iv,id,sizeof(id)); end=strchr(iv,'}'); if (!end) end=iv+strlen(iv);
        tk=strstr(iv,"\"text\"");
        if (tk&&tk<end&&(tv=find_string(tk,"\"text\""))&&tv<end) copy_json(tv,title,sizeof(title));
        (void)add_video(id,title); p=iv+strlen(iv);
    }
    return g_video_count-before;
}
static int parse_piped(const char *json) {
    const char *p=json; int before=g_video_count;
    while ((p=strstr(p,"\"url\"")) && g_video_count<MAX_VIDEOS) {
        char path[128], title[TITLE_CAPACITY]="", id[32]; const char *uv=find_string(p,"\"url\""), *v=NULL, *tk, *tv; size_t n=0;
        if (!uv) { p+=5; continue; }
        copy_json(uv,path,sizeof(path));
        if (!strncmp(path,"/watch?v=",9)) v=path+9;
        else if (!strncmp(path,"https://www.youtube.com/watch?v=",32)) v=path+32;
        else if (!strncmp(path,"https://youtube.com/watch?v=",28)) v=path+28;
        if (v) { while(v[n]&&v[n]!='&'&&n+1<sizeof(id)){id[n]=v[n];++n;} id[n]='\0';
            tk=strstr(uv,"\"title\""); if(tk&&(tv=find_string(tk,"\"title\""))) copy_json(tv,title,sizeof(title)); (void)add_video(id,title); }
        p=uv+strlen(uv);
    }
    return g_video_count-before;
}
static int fetch_feed(void) {
    static char response[RESPONSE_CAPACITY]; char body[768], url[320];
    const int trending=g_search_index==0; const char *query=g_searches[g_search_index];
    const char *endpoint=trending?"https://youtube.com/youtubei/v1/browse":"https://youtube.com/youtubei/v1/search";
    size_t bytes=0; int status, parsed;
    g_video_count=g_selected=g_scroll=0;
    if (trending) snprintf(body,sizeof(body),"{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.60.19\",\"hl\":\"en\",\"gl\":\"US\"}},\"browseId\":\"FEtrending\"}");
    else snprintf(body,sizeof(body),"{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.60.19\",\"hl\":\"en\",\"gl\":\"US\"}},\"query\":\"%s\"}",query);
    status=http_request(endpoint,"POST",body,response,sizeof(response),&bytes);
    if(status>=200&&status<300) {
        parsed=parse_innertube(response);
        if(g_video_count) { snprintf(g_status,sizeof(g_status),"YOUTUBE %s HTTP_STATUS=%d BYTES=%u",trending?"BROWSE":"SEARCH",status,(unsigned)bytes); return 0; }
        snprintf(g_status,sizeof(g_status),"YOUTUBE PARSED=0 HTTP_STATUS=%d BYTES=%u",status,(unsigned)bytes);
    } else snprintf(g_status,sizeof(g_status),"YOUTUBE %s HTTP_STATUS=%d BYTES=%u",status<0?"HTTP_ERROR":"HTTP_STATUS",status,(unsigned)bytes);
    if(trending) snprintf(url,sizeof(url),"https://private.coffee/api/v1/trending?region=US");
    else snprintf(url,sizeof(url),"https://private.coffee/api/v1/search?q=%s&filter=videos",query);
    bytes=0; status=http_request(url,"GET",NULL,response,sizeof(response),&bytes);
    if(status>=200&&status<300 && parse_piped(response)>0) {
        snprintf(g_status,sizeof(g_status),"PRIVATE.COFFEE HTTP_STATUS=%d BYTES=%u",status,(unsigned)bytes); return 0;
    }
    if(status>=200&&status<300) snprintf(g_status,sizeof(g_status),"PRIVATE.COFFEE PARSED=0 HTTP_STATUS=%d BYTES=%u",status,(unsigned)bytes);
    else snprintf(g_status,sizeof(g_status),"PRIVATE.COFFEE HTTP_STATUS=%d BYTES=%u",status,(unsigned)bytes);
    return -1;
}

/* Compact 5x7 font glyphs for digits, uppercase, and common status punctuation. */
static const uint8_t font[40][5]={{62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},{24,20,18,127,16},{39,69,69,69,57},{62,73,73,73,50},{1,113,9,5,3},{54,73,73,73,54},{38,73,73,73,62},{126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},{63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},{7,8,112,8,7},{97,81,73,69,67},{0,54,54,0,0},{32,16,8,4,2},{0,96,96,0,0},{2,1,81,9,6}};
static uint32_t rgb(int r,int g,int b){return OPAQUE|((uint32_t)r<<16)|((uint32_t)g<<8)|(uint32_t)b;}
static void pixel(uint32_t *fb,int x,int y,uint32_t c){if(x>=0&&y>=0&&x<SCREEN_W&&y<SCREEN_H)fb[(size_t)y*SCREEN_W+x]=c;}
static void fill(uint32_t *fb,int x,int y,int w,int h,uint32_t c){int a,b;for(b=y;b<y+h;b++)for(a=x;a<x+w;a++)pixel(fb,a,b,c);}
static void text(uint32_t *fb,int x,int y,const char *s,int scale,uint32_t c){for(;*s;s++,x+=6*scale){int k=-1,a,b;unsigned char ch=(unsigned char)*s;if(ch>='0'&&ch<='9')k=ch-'0';else if(ch>='A'&&ch<='Z')k=10+ch-'A';else if(ch>='a'&&ch<='z')k=10+ch-'a';else if(ch==':')k=36;else if(ch=='/')k=37;else if(ch=='.')k=38;else if(ch=='?')k=39;if(ch=='-'){fill(fb,x,y+3*scale,4*scale,scale,c);continue;}if(k<0)continue;for(a=0;a<5;a++)for(b=0;b<7;b++)if(font[k][a]&(1u<<b))fill(fb,x+a*scale,y+b*scale,scale,scale,c);}}
static void render(void){uint32_t *fb=g_frames[g_frame_index];int row;if(!fb)return;fill(fb,0,0,SCREEN_W,SCREEN_H,rgb(10,12,18));
    /* Keep all title/header elements clear of the upper-left system overlay. */
    fill(fb,64,114,1792,5,rgb(240,40,64));text(fb,84,152,"SMARTTUBE PS4",7,rgb(248,249,252));text(fb,86,224,g_searches[g_search_index],3,rgb(255,75,92));
    fill(fb,80,295,1760,66,rgb(28,32,42));fill(fb,80,295,8,66,rgb(240,40,64));text(fb,112,316,g_status,3,rgb(220,226,238));
    fill(fb,80,395,1760,550,rgb(19,22,30));text(fb,112,422,"VIDEOS",3,rgb(130,145,170));
    for(row=0;row<VISIBLE_ROWS;row++){int i=g_scroll+row,y=470+row*58;if(i>=g_video_count)break;if(i==g_selected)fill(fb,104,y-10,1710,50,rgb(48,34,42));text(fb,128,y,g_videos[i].title,2,i==g_selected?rgb(255,255,255):rgb(196,203,216));}
    if(!g_video_count)text(fb,128,492,"NO VIDEOS - TRIANGLE TO RETRY SEARCH",2,rgb(190,198,210));
    fill(fb,80,970,1760,55,rgb(22,26,35));text(fb,104,988,"UP DOWN SCROLL",2,rgb(150,164,188));text(fb,560,988,"TRIANGLE SEARCH",2,rgb(150,164,188));text(fb,1480,988,"OPTIONS EXIT",2,rgb(150,164,188));
}
int main(int argc,char **argv){int running=1;uint32_t prev=0;(void)argc;(void)argv;setvbuf(stdout,NULL,_IONBF,0);init_user();if(init_video()!=0){shutdown_video();return 1;}if(g_user_id>=0)(void)scePadInit();if(init_http()==0)(void)fetch_feed();
    while(running){OrbisPadData d;uint32_t buttons=0,pressed;memset(&d,0,sizeof(d));if(g_user_id>=0&&scePadReadState(0,&d)==0)buttons=d.buttons;pressed=buttons&~prev;
        if(pressed&ORBIS_PAD_BUTTON_OPTIONS)running=0;
        if(pressed&ORBIS_PAD_BUTTON_UP&&g_selected>0)--g_selected;
        if(pressed&ORBIS_PAD_BUTTON_DOWN&&g_selected+1<g_video_count)++g_selected;
        if(g_selected<g_scroll)g_scroll=g_selected;if(g_selected>=g_scroll+VISIBLE_ROWS)g_scroll=g_selected-VISIBLE_ROWS+1;
        if(pressed&ORBIS_PAD_BUTTON_TRIANGLE){g_search_index=(g_search_index+1)%(int)(sizeof(g_searches)/sizeof(g_searches[0]));if(g_http_id>=0)(void)fetch_feed();}
        render();(void)sceVideoOutSubmitFlip(g_video_handle,g_frame_index,ORBIS_VIDEO_OUT_FLIP_VSYNC,g_flip_arg++);g_frame_index=(g_frame_index+1)%FRAME_BUFFER_COUNT;prev=buttons;sceKernelUsleep(FRAME_INTERVAL_US);}
    shutdown_http();shutdown_video();return 0;}
