#include "youtube_stream.h"
#include "ps4_http_transport.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLAYER_RESPONSE_CAP (1024u*1024u)
#define PLAYER_URL_CAP 4096u

static int valid_id(const char *s) {
    size_t i;
    if(!s || strlen(s)!=11) return 0;
    for(i=0;i<11;i++) {
        unsigned char c=(unsigned char)s[i];
        if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||
             (c>='0'&&c<='9')||c=='_'||c=='-')) return 0;
    }
    return 1;
}
static const char *skip_ws(const char *p,const char *end) {
    while(p<end && (*p==' '||*p=='\t'||*p=='\r'||*p=='\n')) p++;
    return p;
}
static const char *skip_json_string(const char *p,const char *end) {
    if(p>=end||*p!='"') return NULL;
    p++;
    while(p<end) {
        if(*p=='\\') { p++; if(p<end)p++; continue; }
        if(*p=='"') return p+1;
        p++;
    }
    return NULL;
}
static const char *skip_json_value(const char *p,const char *end) {
    p=skip_ws(p,end);
    if(p>=end) return NULL;
    if(*p=='"') return skip_json_string(p,end);
    if(*p=='{'||*p=='[') {
        char open=*p,close=open=='{'?'}':']';
        int depth=0;
        while(p<end) {
            if(*p=='"') { const char *q=skip_json_string(p,end); if(!q)return NULL; p=q; continue; }
            if(*p==open) depth++;
            else if(*p==close) { depth--; if(depth==0)return p+1; }
            p++;
        }
        return NULL;
    }
    while(p<end && *p!=',' && *p!=']' && *p!='}' && *p!=' ' &&
          *p!='\r' && *p!='\n' && *p!='\t') p++;
    return p;
}
static int json_string_decode(const char *p,const char *end,char *out,size_t cap) {
    size_t n=0;
    if(!p||p>=end||*p!='"'||!out||cap==0)return 0;
    p++;
    while(p<end && *p!='"') {
        unsigned char c=(unsigned char)*p++;
        if(c=='\\') {
            unsigned cp=0; int i;
            if(p>=end)return 0;
            c=(unsigned char)*p++;
            if(c=='"'||c=='\\'||c=='/') { }
            else if(c=='b') c='\b';
            else if(c=='f') c='\f';
            else if(c=='n') c='\n';
            else if(c=='r') c='\r';
            else if(c=='t') c='\t';
            else if(c=='u') {
                for(i=0;i<4;i++) {
                    unsigned char h;
                    if(p>=end)return 0;
                    h=(unsigned char)*p++;
                    cp<<=4;
                    if(h>='0'&&h<='9')cp|=h-'0';
                    else if(h>='a'&&h<='f')cp|=h-'a'+10;
                    else if(h>='A'&&h<='F')cp|=h-'A'+10;
                    else return 0;
                }
                if(cp<0x80)c=(unsigned char)cp;
                else if(cp<0x800) {
                    if(n+2>=cap)return 0;
                    out[n++]=(char)(0xc0|(cp>>6));
                    c=(unsigned char)(0x80|(cp&0x3f));
                } else {
                    if(n+3>=cap)return 0;
                    out[n++]=(char)(0xe0|(cp>>12));
                    out[n++]=(char)(0x80|((cp>>6)&0x3f));
                    c=(unsigned char)(0x80|(cp&0x3f));
                }
            } else return 0;
        }
        if(c<0x20 || n+1>=cap)return 0;
        out[n++]=(char)c;
    }
    if(p>=end||*p!='"')return 0;
    out[n]='\0';
    return 1;
}
/* Finds a direct member of a JSON object and returns its raw value span. */
static int object_member(const char *obj,const char *end,const char *key,
                         const char **value,const char **value_end) {
    const char *p=obj;
    size_t klen=strlen(key);
    if(!obj||obj>=end||*obj!='{')return 0;
    p++;
    while(p<end) {
        const char *ks,*ke,*v,*ve;
        p=skip_ws(p,end);
        if(p>=end||*p=='}')break;
        ks=p;
        ke=skip_json_string(p,end);
        if(!ke)return 0;
        if((size_t)(ke-ks-2)==klen && memcmp(ks+1,key,klen)==0) {
            v=skip_ws(ke,end);
            if(v>=end||*v!=':')return 0;
            v=skip_ws(v+1,end);
            ve=skip_json_value(v,end);
            if(!ve)return 0;
            *value=v; *value_end=ve; return 1;
        }
        v=skip_ws(ke,end);
        if(v>=end||*v!=':')return 0;
        ve=skip_json_value(v+1,end);
        if(!ve)return 0;
        p=skip_ws(ve,end);
        if(p<end&&*p==',')p++;
    }
    return 0;
}
static int json_get_string(const char *obj,const char *end,const char *key,
                           char *out,size_t cap) {
    const char *v,*ve;
    return object_member(obj,end,key,&v,&ve) &&
           json_string_decode(v,ve,out,cap);
}
static unsigned long json_get_number(const char *obj,const char *end,const char *key) {
    const char *v,*ve; char tmp[32]; size_t n;
    if(!object_member(obj,end,key,&v,&ve))return 0;
    n=(size_t)(ve-v); if(n==0||n>=sizeof(tmp))return 0;
    memcpy(tmp,v,n);tmp[n]='\0';return strtoul(tmp,NULL,10);
}
static int allowed_media_url(const char *url) {
    const char *host,*end; size_t n;
    if(!url||strncmp(url,"https://",8)!=0)return 0;
    host=url+8;end=strpbrk(host,"/:?#");
    if(!end)return 0;
    n=(size_t)(end-host);
    if(n<14||n>253||memchr(host,'@',n)||memchr(host,'\\',n))return 0;
    if(n>=14 && memcmp(host+n-14,".googlevideo.com",14)==0)return 1;
    return n==14 && memcmp(host,"googlevideo.com",14)==0;
}
static int find_progressive_format(const char *json,size_t len,char *url,
                                   size_t cap,char *reason,size_t reason_cap) {
    const char *end=json+len,*p,*arr,*arr_end;
    unsigned long best=0;
    char best_url[PLAYER_URL_CAP]={0};
    p=strstr(json,"\"formats\"");
    if(!p||p>=end) { snprintf(reason,reason_cap,"NO PROGRESSIVE FORMATS");return -1; }
    p=strchr(p,':'); if(!p||p>=end)return -1;
    arr=skip_ws(p+1,end);
    if(arr>=end||*arr!='[') { snprintf(reason,reason_cap,"FORMATS NOT ARRAY");return -1; }
    arr_end=arr+1;
    while(arr_end<end && *arr_end!=']') {
        const char *obj,*obj_end,*q; char mime[256],candidate[PLAYER_URL_CAP];
        unsigned long bitrate;
        arr_end=skip_ws(arr_end,end);
        if(arr_end<end&&*arr_end==','){arr_end++;continue;}
        if(arr_end>=end||*arr_end==']')break;
        if(*arr_end!='{') { q=skip_json_value(arr_end,end); if(!q)break; arr_end=q;continue; }
        obj=arr_end;obj_end=skip_json_value(obj,end);if(!obj_end)break;
        if(json_get_string(obj,obj_end,"mimeType",mime,sizeof(mime)) &&
           strstr(mime,"video/mp4") && strstr(mime,"avc1") && strstr(mime,"mp4a") &&
           json_get_string(obj,obj_end,"url",candidate,sizeof(candidate)) &&
           allowed_media_url(candidate)) {
            bitrate=json_get_number(obj,obj_end,"bitrate");
            if(!best_url[0]||bitrate>best) {
                snprintf(best_url,sizeof(best_url),"%s",candidate);
                best=bitrate;
            }
        }
        arr_end=obj_end;
    }
    if(!best_url[0]) {
        snprintf(reason,reason_cap,"NO DIRECT H264/AAC MP4 (CIPHER/ADAPTIVE ONLY)");
        return -1;
    }
    if(strlen(best_url)>=cap) { snprintf(reason,reason_cap,"STREAM URL TOO LONG");return -1; }
    snprintf(url,cap,"%s",best_url);
    snprintf(reason,reason_cap,"H264/AAC PROGRESSIVE MP4");
    return 0;
}
int32_t youtube_stream_resolve(const char *video_id,char *url,size_t url_cap,
                               char *reason,size_t reason_cap) {
    char body[512],*response;
    size_t response_size=0;
    int32_t status=0,rc;
    int n;
    if(url&&url_cap)url[0]='\0';
    if(reason&&reason_cap)reason[0]='\0';
    if(!valid_id(video_id)||!url||url_cap<32||!reason||reason_cap<8)return -1;
    n=snprintf(body,sizeof(body),
      "{\"context\":{\"client\":{\"clientName\":\"ANDROID_VR\",\"clientVersion\":\"1.60.19\",\"hl\":\"en\",\"gl\":\"US\"}},\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true}",
      video_id);
    if(n<0||(size_t)n>=sizeof(body))return -1;
    response=(char *)malloc(PLAYER_RESPONSE_CAP+1u);
    if(!response) { snprintf(reason,reason_cap,"NO MEMORY");return -1; }
    rc=smarttube_youtube_player_http_post(body,response,PLAYER_RESPONSE_CAP+1u,
                                          &response_size,&status);
    if(rc<0||status!=200) {
        snprintf(reason,reason_cap,"INNERTUBE HTTP %d RC %d",status,rc);
        free(response);return rc<0?rc:-status;
    }
    response[response_size]='\0';
    rc=find_progressive_format(response,response_size,url,url_cap,reason,reason_cap);
    free(response);
    return rc;
}
