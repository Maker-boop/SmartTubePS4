#include "youtube_stream.h"
#include "ps4_http_transport.h"
#include "boot_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLAYER_RESPONSE_CAP (1024u*1024u)
#define PLAYER_URL_CAP 16384u

typedef struct stream_candidate {
    char url[PLAYER_URL_CAP];
    char mime[256];
    unsigned long itag, bitrate, height;
    size_t url_len;
    int valid, has_height, has_direct_url, has_signature_cipher;
    char reject_reason[48];
} stream_candidate_t;
typedef struct client_profile {
 const char *name, *version, *user_agent, *screen;
 const char *client_fields, *request_fields;
} client_profile_t;
static const client_profile_t clients[] = {
 {"IOS","21.26.4",
  "com.google.ios.youtube/21.26.4 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)",
  "",",\"deviceMake\":\"Apple\",\"deviceModel\":\"iPhone16,2\",\"osName\":\"iPhone\",\"osVersion\":\"18.3.2.22D82\"",""},
 {"ANDROID_VR","1.61.48",
  "com.google.android.youtube/1.61.48 (Linux; U; Android 12L; en_US; Quest 3 Build/SQ3A.220705.003)",
  "WATCH",",\"deviceMake\":\"Oculus\",\"deviceModel\":\"Quest 3\",\"osName\":\"Android\",\"osVersion\":\"12L\"",""},
 {"ANDROID","20.10.38",
  "com.google.android.youtube/20.10.38 (Linux; U; Android 13; en_US; Pixel 7 Build/TQ3A.230805.001)",
  "",",\"deviceMake\":\"Google\",\"deviceModel\":\"Pixel 7\",\"osName\":\"Android\",\"osVersion\":\"13\"",""},
 {"ANDROID_TESTSUITE","1.9",
  "com.google.android.youtube/1.9 (Linux; U; Android 12L; en_US; Quest 3 Build/SQ3A.220705.003)",
  "",",\"deviceMake\":\"Oculus\",\"deviceModel\":\"Quest 3\",\"osName\":\"Android\",\"osVersion\":\"12L\"",""},
 {"MWEB","2.20250101.00.00",
  "Mozilla/5.0 (Linux; Android 12; Pixel 7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Mobile Safari/537.36",
  "","",""},
 {"TVHTML5_SIMPLY_EMBEDDED_PLAYER","2.0",
  "Mozilla/5.0 (SMART-TV; LINUX; Tizen 6.5) AppleWebKit/537.36 (KHTML, like Gecko) 85.0.4183.93/6.5 TV Safari/537.36",
  "EMBED","",",\"thirdParty\":{\"embedUrl\":\"https://youtube.com\"}"},
 {"WEB_EMBEDDED_PLAYER","1.20250101.01.00",
  "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36",
  "EMBED","",""}
};
static int valid_id(const char *s) {
 size_t i; if(!s||strlen(s)!=11)return 0;
 for(i=0;i<11;i++){unsigned char c=(unsigned char)s[i];if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return 0;} return 1;
}
static const char *skip_ws(const char *p,const char *end) {
 while(p<end&&(*p==' '||*p==9||*p==10||*p==13))p++;
 return p;
}
static const char *skip_json_string(const char *p,const char *end) {
 if(p>=end||*p!='"')return NULL;
 p++;
 while(p<end){
  if((unsigned char)*p==0x5c){p++;if(p<end)p++;continue;}
  if(*p=='"')return p+1;
  p++;
 }
 return NULL;
}
static const char *skip_json_value(const char *p,const char *end) {
 char stack[64];size_t depth=0;
 p=skip_ws(p,end);if(p>=end)return NULL;
 if(*p=='"')return skip_json_string(p,end);
 if(*p=='{'||*p=='[') {
  stack[depth++]=(*p=='{'?'}':']');p++;
  while(p<end) {
   if(*p=='"') { const char*q=skip_json_string(p,end);if(!q)return NULL;p=q;continue; }
   if(*p=='{'||*p=='[') {
    if(depth>=sizeof(stack))return NULL;
    stack[depth++]=(*p=='{'?'}':']');p++;continue;
   }
   if(*p=='}'||*p==']') {
    if(depth==0||*p!=stack[depth-1])return NULL;
    if(--depth==0)return p+1;
   }
   p++;
  }
  return NULL;
 }
 while(p<end&&*p!=','&&*p!=']'&&*p!='}'&&*p!=' '&&*p!=9&&*p!=10&&*p!=13)p++;
 return p;
}
static int json_string_decode(const char *p,const char *end,char *out,size_t cap) {
 size_t n=0;if(!p||p>=end||*p!='"'||!out||!cap)return 0;p++;
 while(p<end&&*p!='"'){
  unsigned char c=(unsigned char)*p++;
  if(c==0x5c){
   unsigned cp=0;int i;if(p>=end)return 0;c=(unsigned char)*p++;
   if(c=='"'||c==0x5c||c=='/'){}
   else if(c=='b')c=8;else if(c=='f')c=12;else if(c=='n')c=10;else if(c=='r')c=13;else if(c=='t')c=9;
   else if(c=='u'){
    for(i=0;i<4;i++){unsigned char h;if(p>=end)return 0;h=(unsigned char)*p++;cp<<=4;
     if(h>='0'&&h<='9')cp|=h-'0';else if(h>='a'&&h<='f')cp|=h-'a'+10;else if(h>='A'&&h<='F')cp|=h-'A'+10;else return 0;}
    if(cp<0x80)c=(unsigned char)cp;
    else if(cp<0x800){if(n+2>=cap)return 0;out[n++]=(char)(0xc0|(cp>>6));c=(unsigned char)(0x80|(cp&63));}
    else {if(n+3>=cap)return 0;out[n++]=(char)(0xe0|(cp>>12));out[n++]=(char)(0x80|((cp>>6)&63));c=(unsigned char)(0x80|(cp&63));}
   } else return 0;
  }
  if(c<0x20||n+1>=cap)return 0;
  out[n++]=(char)c;
 }
 if(p>=end||*p!='"')return 0;
 out[n]=0;return 1;
}
static int object_member(const char *obj,const char *end,const char *key,const char **value,const char **value_end){const char*p=obj;size_t kl=strlen(key);if(!obj||obj>=end||*obj!='{')return 0;p++;while(p<end){const char*ks,*ke,*v,*ve;p=skip_ws(p,end);if(p>=end||*p=='}')break;ks=p;ke=skip_json_string(p,end);if(!ke)return 0;v=skip_ws(ke,end);if(v>=end||*v!=':')return 0;v=skip_ws(v+1,end);ve=skip_json_value(v,end);if(!ve)return 0;if((size_t)(ke-ks-2)==kl&&!memcmp(ks+1,key,kl)){*value=v;*value_end=ve;return 1;}p=skip_ws(ve,end);if(p<end&&*p==',')p++;}return 0;}
static int json_get_string(const char*o,const char*e,const char*k,char*out,size_t cap){const char*v,*ve;return object_member(o,e,k,&v,&ve)&&json_string_decode(v,ve,out,cap);}
static unsigned long json_get_number(const char*o,const char*e,const char*k){const char*v,*ve;char b[32];size_t n;if(!object_member(o,e,k,&v,&ve))return 0;n=(size_t)(ve-v);if(!n||n>=sizeof(b))return 0;memcpy(b,v,n);b[n]=0;return strtoul(b,NULL,10);}
static unsigned array_count(const char *a,const char *end){unsigned n=0;const char*p;if(!a||a>=end||*a!='[')return 0;p=a+1;while(p<end){const char*q;p=skip_ws(p,end);if(p>=end||*p==']')break;if(*p==','){p++;continue;}q=skip_json_value(p,end);if(!q)break;n++;p=q;}return n;}
static int allowed_media_url(const char *url) {
 const char*h,*e;size_t n;
 if(!url||strncmp(url,"https://",8))return 0;
 h=url+8;e=strpbrk(h,"/:?#");if(!e)return 0;n=(size_t)(e-h);
 if(n<15||n>253||memchr(h,'@',n)||memchr(h,0x5c,n))return 0;
 if(n>=16&&!memcmp(h+n-16,".googlevideo.com",16))return 1;
 return n==15&&!memcmp(h,"googlevideo.com",15);
}
static unsigned target_height(int quality){return quality==1?1080u:quality==2?720u:quality==3?480u:0u;}
static int candidate_better(const stream_candidate_t*a,const stream_candidate_t*b,unsigned target){if(!b->valid)return 1;if(a->has_height&&b->has_height){if(!target)return a->height>b->height||(a->height==b->height&&a->bitrate>b->bitrate);{int aa=a->height<=target,bb=b->height<=target;if(aa!=bb)return aa>bb;if(aa)return a->height>b->height||(a->height==b->height&&a->bitrate>b->bitrate);return a->height<b->height||(a->height==b->height&&a->bitrate>b->bitrate);}}return a->bitrate>b->bitrate;}
static void candidate_read(const char *o,const char *e,stream_candidate_t *c) {
    const char *url_value=NULL,*url_end=NULL,*cipher_value=NULL,*cipher_end=NULL;
    const char *mime_value=NULL,*mime_end=NULL;
    char q[32];
    memset(c,0,sizeof(*c));
    c->itag=json_get_number(o,e,"itag");
    c->bitrate=json_get_number(o,e,"bitrate");
    c->height=json_get_number(o,e,"height");
    c->has_height=c->height>0;
    if(!c->has_height&&json_get_string(o,e,"qualityLabel",q,sizeof(q))) {
        c->height=strtoul(q,NULL,10);c->has_height=c->height>0;
    }
    c->has_direct_url=object_member(o,e,"url",&url_value,&url_end);
    c->has_signature_cipher=object_member(o,e,"signatureCipher",&cipher_value,&cipher_end) ||
                            object_member(o,e,"cipher",&cipher_value,&cipher_end);
    if(c->has_direct_url)c->url_len=(size_t)(url_end-url_value-2);
    if(!object_member(o,e,"mimeType",&mime_value,&mime_end)) {
        snprintf(c->reject_reason,sizeof(c->reject_reason),"MISSING_MIMETYPE");return;
    }
    if(!json_string_decode(mime_value,mime_end,c->mime,sizeof(c->mime))) {
        snprintf(c->reject_reason,sizeof(c->reject_reason),"MIMETYPE_DECODE_FAILED");return;
    }
    if(!c->has_direct_url) {
        snprintf(c->reject_reason,sizeof(c->reject_reason),"%s",
                 c->has_signature_cipher?"SIGNATURE_CIPHER_UNSUPPORTED":"MISSING_DIRECT_URL");
        return;
    }
    c->url_len=(size_t)(url_end-url_value-2);
    if(!json_string_decode(url_value,url_end,c->url,sizeof(c->url))) {
        snprintf(c->reject_reason,sizeof(c->reject_reason),"URL_DECODE_FAILED_OR_TOO_LONG");return;
    }
    c->url_len=strlen(c->url);
    if(!allowed_media_url(c->url)) {
        snprintf(c->reject_reason,sizeof(c->reject_reason),"URL_HOST_NOT_ALLOWED");return;
    }
    c->valid=1;
    snprintf(c->reject_reason,sizeof(c->reject_reason),"ACCEPTED");
}
static void scan_formats(const char *arr,const char *end,unsigned target,int allow_mux,
                         int log_adaptive,const char *client,
                         stream_candidate_t *mux,stream_candidate_t *video,
                         stream_candidate_t *audio) {
    const char *p;
    if(!arr||arr>=end||*arr!='[')return;
    p=arr+1;
    while(p<end) {
        const char *oe;stream_candidate_t c;
        p=skip_ws(p,end);if(p>=end||*p==']')break;
        if(*p==','){p++;continue;}
        oe=skip_json_value(p,end);if(!oe)break;
        if(*p=='{') {
            int is_video,is_audio,is_mux;
            candidate_read(p,oe,&c);
            is_video=c.valid&&strstr(c.mime,"video/mp4")&&strstr(c.mime,"avc1");
            is_audio=c.valid&&strstr(c.mime,"audio/mp4")&&strstr(c.mime,"mp4a");
            is_mux=is_video&&strstr(c.mime,"mp4a");
            if(c.valid&&!is_video&&!is_audio)
                snprintf(c.reject_reason,sizeof(c.reject_reason),"UNSUPPORTED_MIME_CODEC");
            else if(is_video&&!is_mux)snprintf(c.reject_reason,sizeof(c.reject_reason),"ACCEPTED_H264_VIDEO");
            else if(is_audio)snprintf(c.reject_reason,sizeof(c.reject_reason),"ACCEPTED_AAC_AUDIO");
            else if(is_mux)snprintf(c.reject_reason,sizeof(c.reject_reason),"ACCEPTED_MUXED_H264_AAC");
            if(log_adaptive) {
                smarttube_boot_log("[STREAM] adaptive candidate client=%s itag=%lu mimeType=%s has_direct_url=%d has_signatureCipher=%d url_len=%u rejection_reason=%s",
                    client?client:"UNKNOWN",c.itag,c.mime[0]?c.mime:"(missing)",
                    c.has_direct_url,c.has_signature_cipher,(unsigned)c.url_len,c.reject_reason);
            }
            if(c.valid) {
                if(allow_mux&&is_mux&&candidate_better(&c,mux,target))*mux=c;
                else if(is_video&&!is_mux&&candidate_better(&c,video,target))*video=c;
                if(is_audio&&(!audio->valid||c.bitrate>audio->bitrate))*audio=c;
            }
        }
        p=oe;
    }
}
static void log_first_adaptive_keys(const char *arr,const char *end,const char *client)
{
    const char *p,*obj_end;
    char keys[768]={0};
    size_t used=0;
    const char *url_value=NULL,*url_end=NULL;
    if(!arr||arr>=end||*arr!='[')return;
    p=skip_ws(arr+1,end);
    if(p>=end||*p!='{')return;
    obj_end=skip_json_value(p,end);
    if(!obj_end)return;
    if(object_member(p,obj_end,"url",&url_value,&url_end))return;
    p++;
    while(p<obj_end) {
        const char *key_end,*value,*value_end;
        char key[96];
        size_t key_len;
        p=skip_ws(p,obj_end);
        if(p>=obj_end||*p=='}')break;
        key_end=skip_json_string(p,obj_end);
        if(!key_end)break;
        key[0]=0;
        if(json_string_decode(p,key_end,key,sizeof(key))) {
            key_len=strlen(key);
            if(key_len&&used+key_len+2<sizeof(keys)) {
                if(used)keys[used++]=',';
                memcpy(keys+used,key,key_len);used+=key_len;keys[used]=0;
            }
        }
        value=skip_ws(key_end,obj_end);
        if(value>=obj_end||*value!=':')break;
        value=skip_ws(value+1,obj_end);
        value_end=skip_json_value(value,obj_end);
        if(!value_end)break;
        p=skip_ws(value_end,obj_end);
        if(p<obj_end&&*p==',')p++;
    }
    smarttube_boot_log("[STREAM] client=%s adaptiveFormats[0] has_direct_url=0 keys=%s",
                       client?client:"UNKNOWN",keys[0]?keys:"(none)");
}

static int extract_streaming(const char*json,size_t len,int quality,const char*client,char*out,size_t outcap,char*audio_out,size_t audio_cap,char*reason,size_t reasoncap){const char*end=json+len,*sd,*sde,*f,*fe,*af,*afe,*ps,*pse,*hv=NULL,*he=NULL;char status[64]="UNKNOWN",playability_reason[512]="",hls[PLAYER_URL_CAP]={0};int hls_present=0,hls_decoded=0,hls_allowed=0;stream_candidate_t mux={0},video={0},audio={0};unsigned nf=0,na=0,target=target_height(quality);if(object_member(json,end,"playabilityStatus",&ps,&pse)){(void)json_get_string(ps,pse,"status",status,sizeof(status));(void)json_get_string(ps,pse,"reason",playability_reason,sizeof(playability_reason));}if(object_member(json,end,"streamingData",&sd,&sde)){if(object_member(sd,sde,"formats",&f,&fe)){nf=array_count(f,fe);scan_formats(f,fe,target,1,0,client,&mux,&video,&audio);}if(object_member(sd,sde,"adaptiveFormats",&af,&afe)){na=array_count(af,afe);scan_formats(af,afe,target,0,1,client,&mux,&video,&audio);log_first_adaptive_keys(af,afe,client);} hls_present=object_member(sd,sde,"hlsManifestUrl",&hv,&he);
 if(hls_present)hls_decoded=json_string_decode(hv,he,hls,sizeof(hls));
 if(hls_decoded)hls_allowed=allowed_media_url(hls);
}smarttube_boot_log("[STREAM] client=%s playabilityStatus.status=%s reason=%s formats=%u adaptiveFormats=%u",client?client:"UNKNOWN",status,playability_reason[0]?playability_reason:"(none)",nf,na);
smarttube_boot_log("[STREAM] client=%s hlsManifestUrl present=%d decoded=%d url_len=%u accepted=%d",client?client:"UNKNOWN",hls_present,hls_decoded,(unsigned)(hls_decoded?strlen(hls):(hls_present?(size_t)(he-hv-2):0)),hls_allowed);if(video.valid&&audio.valid)smarttube_boot_log("[STREAM] adaptive pair video itag=%lu mime=%s audio itag=%lu mime=%s (separate tracks)",video.itag,video.mime,audio.itag,audio.mime);/* HLS is the preferred single-source stream. It can carry HD video and AAC audio without requiring a client-side muxer. */if(hls[0]&&hls_allowed){if(strlen(hls)>=outcap){snprintf(reason,reasoncap,"HLS URL TOO LONG");return -1;}strcpy(out,hls);smarttube_boot_log("[STREAM] selected itag=0 mime=application/vnd.apple.mpegurl source=hlsManifestUrl priority=1");snprintf(reason,reasoncap,"HLS MANIFEST");return 1;}if(mux.valid){if(strlen(mux.url)>=outcap){snprintf(reason,reasoncap,"STREAM URL TOO LONG");return -1;}strcpy(out,mux.url);smarttube_boot_log("[STREAM] selected itag=%lu mime=%s source=progressive priority=2",mux.itag,mux.mime);snprintf(reason,reasoncap,"H264/AAC PROGRESSIVE MP4");return 0;}if(video.valid&&audio.valid){
 if(strlen(video.url)>=outcap||strlen(audio.url)>=audio_cap){snprintf(reason,reasoncap,"ADAPTIVE URL TOO LONG");return -1;}
 strcpy(out,video.url);strcpy(audio_out,audio.url);
 smarttube_boot_log("[STREAM] selected adaptive video itag=%lu bitrate=%lu height=%lu url_bytes=%u; audio itag=%lu bitrate=%lu url_bytes=%u",
   video.itag,video.bitrate,video.height,(unsigned)strlen(video.url),
   audio.itag,audio.bitrate,(unsigned)strlen(audio.url));
 snprintf(reason,reasoncap,"ADAPTIVE H264/AAC PAIR");
 return 2;
}snprintf(reason,reasoncap,"NO DIRECT PROGRESSIVE OR HLS SOURCE");return -1;}
/* Keep HTTP error diagnostics useful without dumping the raw response body. */
static void log_player_http_error(const char *client,const char *response,
                                  size_t response_size,int32_t status,int32_t rc) {
    const char *error_object=NULL,*error_end=NULL;
    char api_status[64]="UNKNOWN";
    unsigned long api_code=0;
    if(response && response_size>0 &&
       object_member(response,response+response_size,"error",&error_object,&error_end)) {
        (void)json_get_string(error_object,error_end,"status",api_status,sizeof(api_status));
        api_code=json_get_number(error_object,error_end,"code");
    }
    smarttube_boot_log("[STREAM] client=%s HTTP %d transport_rc=%d response_body_bytes=%u error_code=%lu error_status=%s (body omitted)",
        client?client:"UNKNOWN",status,rc,(unsigned)response_size,api_code,api_status);
}
int32_t youtube_stream_resolve(const char *video_id,int quality,char *url,
                                size_t url_cap,char *audio_url,size_t audio_url_cap,
                                char *reason,size_t reason_cap) {
    char body[2048],*response,visitor_id[512]={0},visitor_field[600]={0};
    size_t response_size=0;
    int32_t status=0,rc;
    unsigned i;
    if(url&&url_cap)url[0]=0;
    if(audio_url&&audio_url_cap)audio_url[0]=0;
    if(reason&&reason_cap)reason[0]=0;
    if(!valid_id(video_id)||!url||url_cap<32||!audio_url||audio_url_cap<32||!reason||reason_cap<8)return -1;
    if(smarttube_youtube_visitor_data(visitor_id,sizeof(visitor_id))==0) {
        size_t vn;int safe=1;
        for(vn=0;visitor_id[vn];vn++) {
            unsigned char c=(unsigned char)visitor_id[vn];
            if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||
                 (c>='0'&&c<='9')||c=='_'||c=='-'||c=='=')) {safe=0;break;}
        }
        if(!safe)visitor_id[0]=0;
        else if(snprintf(visitor_field,sizeof(visitor_field),",\"visitorData\":\"%s\"",visitor_id)>=(int)sizeof(visitor_field))
            visitor_id[0]=visitor_field[0]=0;
    }
    smarttube_boot_log("[STREAM] visitorData available=%d length=%u",
                       visitor_id[0]!=0,(unsigned)strlen(visitor_id));
    response=(char *)malloc(PLAYER_RESPONSE_CAP+1u);
    if(!response){snprintf(reason,reason_cap,"NO MEMORY");return -1;}
    for(i=0;i<sizeof(clients)/sizeof(clients[0]);i++) {
        const client_profile_t *cl=&clients[i];
        int n;
        if(cl->screen[0]) {
            n=snprintf(body,sizeof(body),
                "{\"context\":{\"client\":{\"clientName\":\"%s\","
                "\"clientVersion\":\"%s\",\"hl\":\"en\",\"gl\":\"US\","
                "\"clientScreen\":\"%s\"%s%s}},\"videoId\":\"%s\","
                "\"contentCheckOk\":true,\"racyCheckOk\":true%s}",
                cl->name,cl->version,cl->screen,cl->client_fields,visitor_field,video_id,cl->request_fields);
        } else {
            n=snprintf(body,sizeof(body),
                "{\"context\":{\"client\":{\"clientName\":\"%s\","
                "\"clientVersion\":\"%s\",\"hl\":\"en\",\"gl\":\"US\"%s%s}},"
                "\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true%s}",
                cl->name,cl->version,cl->client_fields,visitor_field,video_id,cl->request_fields);
        }
        if(n<0||(size_t)n>=sizeof(body)) {
            smarttube_boot_log("[STREAM] client=%s playabilityStatus.status=REQUEST_BUILD_FAILED reason=REQUEST TOO LARGE",cl->name);
            continue;
        }
        response_size=0;status=0;response[0]=0;
        rc=smarttube_youtube_player_http_post(body,cl->name,cl->version,
             cl->user_agent,visitor_id[0]?visitor_id:NULL,response,PLAYER_RESPONSE_CAP+1u,&response_size,&status);
        smarttube_boot_log("[STREAM] client=%s http=%d rc=%d response_bytes=%u",cl->name,status,rc,(unsigned)response_size);
        if(rc<0||status!=200||response_size>PLAYER_RESPONSE_CAP) {
            log_player_http_error(cl->name,response,response_size,status,rc);
            smarttube_boot_log("[STREAM] client=%s playabilityStatus.status=HTTP_ERROR reason=HTTP %d transport_rc=%d",cl->name,status,rc);
            continue;
        }
        response[response_size]=0;
        rc=extract_streaming(response,response_size,quality,cl->name,
                             url,url_cap,audio_url,audio_url_cap,reason,reason_cap);
        if(rc==0||rc==1||rc==2){free(response);memset(visitor_id,0,sizeof(visitor_id));return rc==1?0:rc;}
        smarttube_boot_log("[STREAM] client=%s resolver_attempt=FAILED detail=%s",
                           cl->name,reason);
    }
    free(response);memset(visitor_id,0,sizeof(visitor_id));
    return -1;
}
