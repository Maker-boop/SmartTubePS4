/* Authenticated YouTube channel identity lookup. All I/O runs on this worker. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <orbis/libkernel.h>
#include "youtube_profile.h"
#include "google_oauth.h"
#include "ps4_http_transport.h"
#include "thumbnail_decode.h"
#include "boot_log.h"
#define YT_CHANNEL_URL "https://www.googleapis.com/youtube/v3/channels?part=snippet&mine=true"
#define YT_PROFILE_RESPONSE_CAP 65536u
#define YT_AVATAR_ENCODED_CAP (512u * 1024u)
#define YT_AVATAR_CACHE "/data/SmartTubePS4/avatar.jpg"
#define YT_AVATAR_TEMP "/data/SmartTubePS4/avatar.jpg.tmp"
extern void smarttube_network_lock(void);
extern void smarttube_network_unlock(void);
static OrbisPthread s_thread;
static OrbisPthreadMutex s_mutex;
static int s_mutex_ready,s_thread_started;
static volatile int s_cancel;
static st_profile_snapshot_t s_profile={0,"",NULL,0,0};
static uint8_t *s_avatar_pixels;
static int s_avatar_width,s_avatar_height;
/* Render snapshots may outlive the profile mutex unlock. Retain replaced
   avatar buffers until shutdown instead of freeing memory another frame may read. */
static uint8_t *s_retired_avatar_pixels[8];
static unsigned s_retired_avatar_count;
static void profile_set(int state,const char *name){
    if(s_mutex_ready)(void)scePthreadMutexLock(&s_mutex);
    s_profile.state=state;
    if(name)snprintf(s_profile.channel_name,sizeof(s_profile.channel_name),"%s",name);
    if(state<0)s_profile.channel_name[0]=0;
    s_profile.avatar_pixels=s_avatar_pixels;
    s_profile.avatar_width=s_avatar_width;
    s_profile.avatar_height=s_avatar_height;
    if(s_mutex_ready)(void)scePthreadMutexUnlock(&s_mutex);
}
void smarttube_profile_snapshot(st_profile_snapshot_t *out){
    if(!out)return;
    if(s_mutex_ready)(void)scePthreadMutexLock(&s_mutex);
    *out=s_profile;
    if(s_mutex_ready)(void)scePthreadMutexUnlock(&s_mutex);
}
static int json_string_value(const char *json,const char *key,char *out,size_t cap){
    char needle[64];const char *p;size_t n=0;
    if(!json||!key||!out||cap<2)return 0;
    if(snprintf(needle,sizeof(needle),"\"%s\"",key)>=(int)sizeof(needle))return 0;
    p=strstr(json,needle);if(!p||(p=strchr(p+strlen(needle),':'))==NULL)return 0;
    ++p;while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')++p;
    if(*p++!='"')return 0;
    while(*p&&*p!='"'){
        unsigned char ch=(unsigned char)*p++;
        if(ch=='\\'){
            ch=(unsigned char)*p++;
            if(ch=='"'||ch=='\\'||ch=='/'){}
            else if(ch=='n'||ch=='r'||ch=='t')ch=' ';
            else return 0;
        }
        if(ch<0x20||n+1>=cap)return 0;
        out[n++]=(char)ch;
    }
    if(*p!='"'||n==0)return 0;
    out[n]=0;return 1;
}
static int load_cached_avatar(uint8_t **pixels,int *width,int *height){
    FILE *f=fopen(YT_AVATAR_CACHE,"rb");long len;uint8_t *data;int rc;
    if(!f)return -1;
    if(fseek(f,0,SEEK_END)!=0||(len=ftell(f))<=0||len>(long)YT_AVATAR_ENCODED_CAP){fclose(f);return -1;}
    rewind(f);data=(uint8_t *)malloc((size_t)len);if(!data){fclose(f);return -1;}
    if(fread(data,1,(size_t)len,f)!=(size_t)len){fclose(f);free(data);return -1;}
    fclose(f);smarttube_boot_log("[PROFILE] cached avatar decode begin bytes=%ld",len);
    rc=smarttube_thumbnail_decode_jpeg(data,(size_t)len,pixels,width,height);
    smarttube_boot_log("[PROFILE] cached avatar decode rc=%d size=%dx%d",rc,rc==0?*width:0,rc==0?*height:0);
    memset(data,0,(size_t)len);free(data);return rc;
}
static int avatar_jpeg_url(const char *source,char *out,size_t cap){
    const char *eq;size_t prefix;
    static const char suffix[]="=s240-c-k-c0x00ffffff-no-rj";
    if(!source||!out||cap<sizeof(suffix))return 0;
    if(strncmp(source,"https://yt3.ggpht.com/",22)!=0&&
       strncmp(source,"https://yt3.googleusercontent.com/",34)!=0)return 0;
    eq=strchr(source,'=');
    prefix=eq?(size_t)(eq-source):strlen(source);
    if(prefix+sizeof(suffix)>cap)return 0;
    memcpy(out,source,prefix);memcpy(out+prefix,suffix,sizeof(suffix));
    return 1;
}
static int fetch_avatar(const char *url,uint8_t **pixels,int *width,int *height){
    uint8_t *encoded;size_t size=0;FILE *f;int rc;char jpeg_url[2048];
    smarttube_boot_log("[PROFILE] avatar cache lookup begin");
    if(load_cached_avatar(pixels,width,height)==0){smarttube_boot_log("[PROFILE] avatar cache decode complete");return 0;}
    smarttube_boot_log("[PROFILE] avatar cache miss; downloading remote JPEG");
    encoded=(uint8_t *)malloc(YT_AVATAR_ENCODED_CAP);if(!encoded)return -1;
    smarttube_boot_log("[PROFILE] avatar HTTP download begin");
    if(!avatar_jpeg_url(url,jpeg_url,sizeof(jpeg_url))){free(encoded);return -1;}
    smarttube_network_lock();
    rc=smarttube_avatar_http_get(jpeg_url,encoded,YT_AVATAR_ENCODED_CAP,&size);
    smarttube_network_unlock();
    smarttube_boot_log("[PROFILE] avatar HTTP download rc=%d bytes=%u",rc,(unsigned)size);
    if(rc==0&&size>0){
        (void)mkdir("/data/SmartTubePS4",0700);
        f=fopen(YT_AVATAR_TEMP,"wb");
        if(f){
            if(fwrite(encoded,1,size,f)==size&&fflush(f)==0){
                fclose(f);f=NULL;(void)rename(YT_AVATAR_TEMP,YT_AVATAR_CACHE);
            }
            if(f)fclose(f);
            else (void)remove(YT_AVATAR_TEMP);
        }
        smarttube_boot_log("[PROFILE] avatar image decode begin bytes=%u",(unsigned)size);
        rc=smarttube_thumbnail_decode_jpeg(encoded,size,pixels,width,height);
        smarttube_boot_log("[PROFILE] avatar image decode rc=%d size=%dx%d",rc,rc==0?*width:0,rc==0?*height:0);
    }
    memset(encoded,0,YT_AVATAR_ENCODED_CAP);free(encoded);return rc;
}
static void *profile_worker(void *unused){
    char token[4096],*response=NULL,name[ST_PROFILE_NAME_CAP],avatar_url[2048];
    uint8_t *avatar_pixels=NULL;int avatar_width=0,avatar_height=0;
    size_t response_size=0;int32_t status=0,rc;
    (void)unused;memset(token,0,sizeof(token));name[0]=0;avatar_url[0]=0;
    smarttube_boot_log("[PROFILE] worker start");
    response=(char *)malloc(YT_PROFILE_RESPONSE_CAP+1u);
    if(!response){profile_set(-1,NULL);return NULL;}
    smarttube_boot_log("[PROFILE] requesting OAuth access token");
    if(s_cancel||smarttube_oauth_access_token(token,sizeof(token))!=0)goto failed;
    smarttube_boot_log("[PROFILE] OAuth access token ready");
    if(s_cancel)goto failed;
    smarttube_network_lock();
    rc=smarttube_youtube_api_http_get(YT_CHANNEL_URL,token,response,
            YT_PROFILE_RESPONSE_CAP+1u,&response_size,&status);
    smarttube_network_unlock();
    smarttube_boot_log("[PROFILE] channels API rc=%d http=%d bytes=%u",rc,status,(unsigned)response_size);
    if(rc||status!=200||response_size==0||response_size>YT_PROFILE_RESPONSE_CAP)goto failed;
    response[response_size]=0;
    smarttube_boot_log("[PROFILE] channels JSON parse begin");
    if(!json_string_value(response,"title",name,sizeof(name)))goto failed;
    smarttube_boot_log("[PROFILE] channels JSON parse complete; channel title length=%u",(unsigned)strlen(name));
    {
        const char *quality=strstr(response,"\"high\"");
        if(!quality)quality=strstr(response,"\"medium\"");
        if(!quality)quality=strstr(response,"\"default\"");
        if(quality)(void)json_string_value(quality,"url",avatar_url,sizeof(avatar_url));
    }
    if(avatar_url[0])smarttube_boot_log("[PROFILE] avatar URL extracted; decode/download path begin");
    if(avatar_url[0]&&fetch_avatar(avatar_url,&avatar_pixels,&avatar_width,&avatar_height)==0){
        if(s_mutex_ready)(void)scePthreadMutexLock(&s_mutex);
        if(s_avatar_pixels && s_retired_avatar_count<8u)
            s_retired_avatar_pixels[s_retired_avatar_count++]=s_avatar_pixels;
        /* If the small retirement list is full, intentionally retain the old
           allocation rather than risk freeing a pointer held by the renderer. */
        s_avatar_pixels=avatar_pixels;s_avatar_width=avatar_width;s_avatar_height=avatar_height;
        s_profile.avatar_pixels=s_avatar_pixels;s_profile.avatar_width=s_avatar_width;
        s_profile.avatar_height=s_avatar_height;
        if(s_mutex_ready)(void)scePthreadMutexUnlock(&s_mutex);
        smarttube_boot_log("[PROFILE] avatar published to UI");
        avatar_pixels=NULL;
    }
    profile_set(2,name);
    goto done;
failed:
    smarttube_boot_log("[PROFILE] worker failed; preserving app and cached account data");
    profile_set(-1,NULL);
done:
    if(avatar_pixels)smarttube_thumbnail_free(avatar_pixels);
    smarttube_boot_log("[PROFILE] worker cleanup begin");
    memset(token,0,sizeof(token));memset(response,0,YT_PROFILE_RESPONSE_CAP);
    free(response);return NULL;
}
int smarttube_profile_start(void){
    if(!s_mutex_ready){
        if(scePthreadMutexInit(&s_mutex,NULL,"stb_profile")!=0)return -1;
        s_mutex_ready=1;
    }
    if(s_thread_started){
        st_profile_snapshot_t current;smarttube_profile_snapshot(&current);
        if(current.state==1||current.state==2)return 0;
        (void)scePthreadJoin(s_thread,NULL);s_thread_started=0;
    }
    s_cancel=0;profile_set(1,NULL);
    {
        OrbisPthreadAttr attr;
        int attr_rc=scePthreadAttrInit(&attr);
        if(attr_rc!=0){
            smarttube_boot_log("[PROFILE] pthread attr init failed rc=%d",attr_rc);
            profile_set(-1,NULL);return -1;
        }
        attr_rc=scePthreadAttrSetstacksize(&attr,512u*1024u);
        if(attr_rc!=0){
            smarttube_boot_log("[PROFILE] pthread stack size 512KB rejected rc=%d",attr_rc);
            (void)scePthreadAttrDestroy(&attr);
            profile_set(-1,NULL);return -1;
        }
        smarttube_boot_log("[PROFILE] creating worker with 512KB stack");
        attr_rc=scePthreadCreate(&s_thread,&attr,profile_worker,NULL,"stb_profile");
        (void)scePthreadAttrDestroy(&attr);
        if(attr_rc!=0){
            smarttube_boot_log("[PROFILE] pthread create failed rc=%d",attr_rc);
            profile_set(-1,NULL);return -1;
        }
    }
    s_thread_started=1;return 0;
}
void smarttube_profile_shutdown(void){
    if(s_thread_started){
        s_cancel=1;(void)scePthreadJoin(s_thread,NULL);s_thread_started=0;
    }
    if(s_avatar_pixels){
        smarttube_thumbnail_free(s_avatar_pixels);s_avatar_pixels=NULL;
        s_avatar_width=s_avatar_height=0;
    }
    { unsigned i; for(i=0;i<s_retired_avatar_count;i++)
        if(s_retired_avatar_pixels[i])smarttube_thumbnail_free(s_retired_avatar_pixels[i]);
      s_retired_avatar_count=0; }
}
