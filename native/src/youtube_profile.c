/* Authenticated YouTube channel identity lookup. All I/O runs on this worker. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <orbis/libkernel.h>
#include "youtube_profile.h"
#include "google_oauth.h"
#include "ps4_http_transport.h"
#define YT_CHANNEL_URL "https://www.googleapis.com/youtube/v3/channels?part=snippet&mine=true"
#define YT_PROFILE_RESPONSE_CAP 65536u
extern void smarttube_network_lock(void);
extern void smarttube_network_unlock(void);
static OrbisPthread s_thread;
static OrbisPthreadMutex s_mutex;
static int s_mutex_ready,s_thread_started;
static volatile int s_cancel;
static st_profile_snapshot_t s_profile={0,""};
static void profile_set(int state,const char *name){
    if(s_mutex_ready)(void)scePthreadMutexLock(&s_mutex);
    s_profile.state=state;
    if(name)snprintf(s_profile.channel_name,sizeof(s_profile.channel_name),"%s",name);
    if(state<0)s_profile.channel_name[0]=0;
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
            else if(ch=='n')ch=' ';
            else if(ch=='r'||ch=='t')ch=' ';
            else return 0;
        }
        if(ch<0x20||n+1>=cap)return 0;
        out[n++]=(char)ch;
    }
    if(*p!='"'||n==0)return 0;
    out[n]=0;return 1;
}
static void *profile_worker(void *unused){
    char token[4096],*response=NULL,name[ST_PROFILE_NAME_CAP];
    size_t response_size=0;int32_t status=0,rc;
    (void)unused;memset(token,0,sizeof(token));name[0]=0;
    response=(char *)malloc(YT_PROFILE_RESPONSE_CAP);
    if(!response){profile_set(-1,NULL);return NULL;}
    if(s_cancel||smarttube_oauth_access_token(token,sizeof(token))!=0)goto failed;
    if(s_cancel)goto failed;
    smarttube_network_lock();
    rc=smarttube_youtube_api_http_get(YT_CHANNEL_URL,token,response,
            YT_PROFILE_RESPONSE_CAP,&response_size,&status);
    smarttube_network_unlock();
    if(rc||status!=200||response_size==0)goto failed;
    response[response_size]=0;
    if(!json_string_value(response,"title",name,sizeof(name)))goto failed;
    profile_set(2,name);
    goto done;
failed:
    profile_set(-1,NULL);
done:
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
    if(scePthreadCreate(&s_thread,NULL,profile_worker,NULL,"stb_profile")!=0){
        profile_set(-1,NULL);return -1;
    }
    s_thread_started=1;return 0;
}
void smarttube_profile_shutdown(void){
    if(!s_thread_started)return;
    s_cancel=1;(void)scePthreadJoin(s_thread,NULL);s_thread_started=0;
}
