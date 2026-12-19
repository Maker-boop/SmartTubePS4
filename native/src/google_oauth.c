/* Google TV limited-input device OAuth. Never logs credentials or tokens. */
#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <orbis/libkernel.h>
#include "google_oauth.h"
#include "boot_log.h"
#include "ps4_http_transport.h"
#ifndef OAUTH_CLIENT_ID
#define OAUTH_CLIENT_ID ""
#endif
#define CFG "/data/SmartTubePS4/oauth.json"
#define USB_CFG "/mnt/usb0/oauth.json"
#define TOK "/data/SmartTubePS4/token.json"
#define TMP "/data/SmartTubePS4/token.json.tmp"
#define SCOPE "https://www.googleapis.com/auth/youtube.readonly"
#define RESP_CAP 16384u
#define FORM_CAP 4096u
extern void smarttube_network_lock(void);
extern void smarttube_network_unlock(void);
static OrbisPthread s_thread;
static OrbisPthreadMutex s_mutex;
static int s_mutex_ready,s_thread_started;
static volatile int s_cancel;
static st_oauth_snapshot_t s_state={0,"SETUP REQUIRED","",""};
static void state_set(int state,const char *msg,const char *url,const char *code);
static int json_str(const char *j,const char *key,char *out,size_t cap);
static int load_config(char *id,size_t ic,char *secret,size_t sc);

static int oauth_mutex_ensure(void){
 if(s_mutex_ready)return 1;
 if(scePthreadMutexInit(&s_mutex,NULL,"stb_oauth")!=0)return 0;
 s_mutex_ready=1;return 1;
}
static int token_file_is_valid(void){
 char b[8192],a[4096],r[4096];FILE *f=fopen(TOK,"rb");size_t n;
 if(!f)return 0;
 (void)chmod(TOK,0600);n=fread(b,1,sizeof(b)-1,f);
 if(ferror(f)){fclose(f);memset(b,0,sizeof(b));return 0;}
 fclose(f);b[n]=0;
 if(!json_str(b,"access_token",a,sizeof(a))||!a[0]||
    !json_str(b,"refresh_token",r,sizeof(r))||!r[0]){
  memset(b,0,sizeof(b));memset(a,0,sizeof(a));memset(r,0,sizeof(r));return 0;
 }
 memset(b,0,sizeof(b));memset(a,0,sizeof(a));memset(r,0,sizeof(r));return 1;
}
int smarttube_oauth_restore(void){
 char id[512],secret[512];int have_config;
 if(!oauth_mutex_ensure())return -1;
 (void)mkdir("/data/SmartTubePS4",0700);
 (void)chmod("/data/SmartTubePS4",0700);
 have_config=load_config(id,sizeof(id),secret,sizeof(secret));
 memset(id,0,sizeof(id));memset(secret,0,sizeof(secret));
 if(token_file_is_valid()){
  state_set(3,"SIGNED IN","","");
  return 1;
 }
 state_set(0,have_config?"SETUP REQUIRED":"UPLOAD /data/SmartTubePS4/oauth.json","","");
 return 0;
}
static void state_set(int state,const char *msg,const char *url,const char *code){
 if(s_mutex_ready)scePthreadMutexLock(&s_mutex);
 s_state.state=state;snprintf(s_state.message,sizeof(s_state.message),"%s",msg?msg:"");
 snprintf(s_state.verification_url,sizeof(s_state.verification_url),"%s",url?url:"");
 snprintf(s_state.user_code,sizeof(s_state.user_code),"%s",code?code:"");
 if(s_mutex_ready)scePthreadMutexUnlock(&s_mutex);
}
void smarttube_oauth_snapshot(st_oauth_snapshot_t *out){if(!out)return;if(s_mutex_ready)scePthreadMutexLock(&s_mutex);*out=s_state;if(s_mutex_ready)scePthreadMutexUnlock(&s_mutex);}
static int json_str(const char *j,const char *key,char *out,size_t cap){
 char needle[96];const char *p;size_t n=0;snprintf(needle,sizeof(needle),"\"%s\"",key);
 p=strstr(j,needle);if(!p||(p=strchr(p+strlen(needle),':'))==NULL)return 0;p++;
 while(*p==' '||*p=='\t'||*p=='\r'||*p=='\n')p++;if(*p++!='"')return 0;
 while(*p&&*p!='"'){unsigned char c=(unsigned char)*p++;
  if(c=='\\'){c=(unsigned char)*p++;if(c=='"'||c=='\\'||c=='/'){}else if(c=='n')c='\n';else if(c=='r')c='\r';else if(c=='t')c='\t';else return 0;}
  if(c<0x20||n+1>=cap)return 0;out[n++]=(char)c;
 }if(*p!='"')return 0;out[n]=0;return 1;
}
static int json_int(const char *j,const char *key,int def){char k[96];const char *p;snprintf(k,sizeof(k),"\"%s\"",key);p=strstr(j,k);if(!p||(p=strchr(p,':'))==NULL)return def;return atoi(p+1);}
static int load_config(char *id,size_t ic,char *secret,size_t sc){
 FILE *f=NULL;char b[2048];size_t n=0;
 id[0]=0;secret[0]=0;
 f=fopen(CFG,"rb");
 if(!f){
  FILE *in=fopen(USB_CFG,"rb");
  if(in){
   (void)mkdir("/data/SmartTubePS4",0700);
   f=fopen(CFG,"wb");
   if(f){
    n=fread(b,1,sizeof(b),in);
    if(n>0&&n<sizeof(b)&&fwrite(b,1,n,f)==n&&fflush(f)==0){
     fclose(f);f=NULL;(void)chmod(CFG,0600);
    }else{fclose(f);f=NULL;remove(CFG);}
   }
   fclose(in);
  }
  f=fopen(CFG,"rb");
 }
 if(f){
  (void)chmod(CFG,0600);
  n=fread(b,1,sizeof(b)-1,f);
  if(ferror(f)){fclose(f);f=NULL;}
  else {fclose(f);f=NULL;b[n]=0;
   if(json_str(b,"client_id",id,ic)&&id[0]){
    (void)json_str(b,"client_secret",secret,sc);
    memset(b,0,sizeof(b));return 1;
   }
  }
 }
 memset(b,0,sizeof(b));
 snprintf(id,ic,"%s",OAUTH_CLIENT_ID);
 secret[0]=0;
 return id[0]!=0;
}
static int enc(char *out,size_t cap,const char *in){static const char h[]="0123456789ABCDEF";size_t n=0;while(*in){unsigned char c=(unsigned char)*in++;if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~'){if(n+1>=cap)return 0;out[n++]=c;}else{if(n+3>=cap)return 0;out[n++]='%';out[n++]=h[c>>4];out[n++]=h[c&15];}}out[n]=0;return 1;}
static int pair(char *form,size_t cap,const char *k,const char *v){char e[2048];size_t n=strlen(form);int w;if(!enc(e,sizeof(e),v))return 0;w=snprintf(form+n,cap-n,"%s%s=%s",n?"&":"",k,e);return w>0&&(size_t)w<cap-n;}
static void esc(char *o,size_t cap,const char *s){size_t n=0;while(*s&&n+2<cap){unsigned char c=*s++;if(c=='"'||c=='\\'){o[n++]='\\';o[n++]=c;}else if(c>=0x20)o[n++]=c;}o[n]=0;}
static int save_tokens(const char *j){
 struct save_work {
  char a[4096],r[4096],t[64],s[512];
  char ea[8192],er[8192],et[128],es[1024],old[8192];
 } *w;
 FILE *f=NULL;size_t old_n=0;long long saved_at=(long long)time(NULL);int ok=0;
 if(!j)return 0;
 w=(struct save_work *)calloc(1,sizeof(*w));
 if(!w){smarttube_boot_log("[OAUTH] token save allocation failed");return 0;}
 smarttube_boot_log("[OAUTH] refresh response JSON parse begin");
 if(!json_str(j,"access_token",w->a,sizeof(w->a))||!w->a[0]){
  smarttube_boot_log("[OAUTH] refresh response missing/invalid access_token");
  goto save_done;
 }
 /* Google refresh responses omit refresh_token. Keep the existing one. */
 if(!json_str(j,"refresh_token",w->r,sizeof(w->r))||!w->r[0]){
  smarttube_boot_log("[OAUTH] refresh response has no refresh_token; loading saved token");
  f=fopen(TOK,"rb");if(!f)goto save_done;
  old_n=fread(w->old,1,sizeof(w->old)-1,f);
  if(ferror(f)){fclose(f);f=NULL;goto save_done;}
  fclose(f);f=NULL;w->old[old_n]=0;
  if(!json_str(w->old,"refresh_token",w->r,sizeof(w->r))||!w->r[0])goto save_done;
 }
 (void)json_str(j,"token_type",w->t,sizeof(w->t));
 (void)json_str(j,"scope",w->s,sizeof(w->s));
 esc(w->ea,sizeof(w->ea),w->a);esc(w->er,sizeof(w->er),w->r);
 esc(w->et,sizeof(w->et),w->t);esc(w->es,sizeof(w->es),w->s);
 (void)mkdir("/data/SmartTubePS4",0700);
 f=fopen(TMP,"wb");if(!f)goto save_done;(void)chmod(TMP,0600);
 if(fprintf(f,"{\"access_token\":\"%s\",\"refresh_token\":\"%s\",\"token_type\":\"%s\",\"scope\":\"%s\",\"expires_in\":%d,\"saved_at\":%lld}\n",w->ea,w->er,w->et,w->es,json_int(j,"expires_in",3600),saved_at)<0||fflush(f)){
  fclose(f);f=NULL;remove(TMP);goto save_done;
 }
 if(fclose(f)){f=NULL;remove(TMP);goto save_done;}f=NULL;
 if(rename(TMP,TOK)){remove(TMP);goto save_done;}
 (void)chmod(TOK,0600);ok=1;
save_done:
 if(f)fclose(f);
 memset(w,0,sizeof(*w));free(w);
 smarttube_boot_log("[OAUTH] token JSON save result=%d (existing refresh token preserved)",ok);
 return ok;
}
static int post(const char *url,const char *form,char *out,size_t cap,size_t *n,int *status){int32_t h=0,rc;smarttube_network_lock();rc=smarttube_oauth_http_post(url,form,out,cap,n,&h);smarttube_network_unlock();*status=(int)h;return rc;}
static void *worker(void *unused){
 smarttube_boot_log("[OAUTH] worker start");
 char id[512],secret[512],form[FORM_CAP],device[1024],code[64],url[256],err[128];char *resp;
 size_t n=0;int status=0,interval,expiry,elapsed=0,rc;(void)unused;
 if(!load_config(id,sizeof(id),secret,sizeof(secret))){state_set(0,"UPLOAD /data/SmartTubePS4/oauth.json","","");return NULL;}
 resp=malloc(RESP_CAP);if(!resp){state_set(-1,"OAUTH MEMORY ERROR","","");return NULL;}
 form[0]=0;if(!pair(form,sizeof(form),"client_id",id)||!pair(form,sizeof(form),"scope",SCOPE)){state_set(-1,"OAUTH CONFIG ERROR","","");goto end;}
 smarttube_boot_log("[OAUTH] requesting device code");
 rc=post("https://oauth2.googleapis.com/device/code",form,resp,RESP_CAP,&n,&status);
 smarttube_boot_log("[OAUTH] device code response rc=%d http=%d bytes=%u",rc,status,(unsigned)n);
 if(rc||status!=200||!json_str(resp,"device_code",device,sizeof(device))||!json_str(resp,"user_code",code,sizeof(code))||!json_str(resp,"verification_url",url,sizeof(url))){state_set(-1,"GOOGLE DEVICE REQUEST FAILED","","");goto end;}
 interval=json_int(resp,"interval",5);if(interval<1)interval=5;expiry=json_int(resp,"expires_in",1800);if(expiry<1)expiry=1800;
 state_set(2,"OPEN GOOGLE URL AND ENTER THIS CODE",url,code);
 form[0]=0;if(!pair(form,sizeof(form),"client_id",id)||!pair(form,sizeof(form),"device_code",device)||!pair(form,sizeof(form),"grant_type","urn:ietf:params:oauth:grant-type:device_code")||(secret[0]&&!pair(form,sizeof(form),"client_secret",secret))){state_set(-1,"OAUTH CONFIG ERROR",url,code);goto end;}
 while(elapsed<expiry&&!s_cancel){if(interval>60)interval=60;sceKernelUsleep((uint32_t)interval*1000000u);elapsed+=interval;if(s_cancel)break;n=0;status=0;smarttube_boot_log("[OAUTH] token poll begin elapsed=%d interval=%d",elapsed,interval);rc=post("https://oauth2.googleapis.com/token",form,resp,RESP_CAP,&n,&status);smarttube_boot_log("[OAUTH] token poll result rc=%d http=%d bytes=%u",rc,status,(unsigned)n);
  if(rc){state_set(-1,"GOOGLE TOKEN REQUEST FAILED",url,code);goto end;}
  if(status==200){int saved=save_tokens(resp);state_set(saved?3:-1,saved?"SIGNED IN":"TOKEN SAVE FAILED",url,code);goto end;}
  err[0]=0;(void)json_str(resp,"error",err,sizeof(err));smarttube_boot_log("[OAUTH] token poll state=%s",err[0]?err:"unknown");if(!strcmp(err,"authorization_pending"))continue;
  if(!strcmp(err,"slow_down")){interval+=5;continue;}if(!strcmp(err,"access_denied")){state_set(-1,"SIGN-IN DENIED",url,code);goto end;}
  if(!strcmp(err,"expired_token")){state_set(-1,"DEVICE CODE EXPIRED",url,code);goto end;}state_set(-1,"GOOGLE SIGN-IN FAILED",url,code);goto end;
 }
 if(s_cancel)state_set(-1,"SIGN-IN CANCELLED",url,code);else state_set(-1,"DEVICE CODE EXPIRED",url,code);
end:memset(id,0,sizeof(id));memset(secret,0,sizeof(secret));memset(device,0,sizeof(device));memset(form,0,sizeof(form));memset(resp,0,RESP_CAP);free(resp);return NULL;
}
int smarttube_oauth_start(void){
 char id[512],secret[512];if(!oauth_mutex_ensure())return -1;
 if(s_thread_started){
  st_oauth_snapshot_t current;smarttube_oauth_snapshot(&current);
  if(current.state==1||current.state==2)return 0;
  (void)scePthreadJoin(s_thread,NULL);s_thread_started=0;
 }
 if(token_file_is_valid()) { state_set(3,"SIGNED IN","",""); return 0; }
 if(!load_config(id,sizeof(id),secret,sizeof(secret))){state_set(0,"UPLOAD /data/SmartTubePS4/oauth.json","","");return 0;}
 memset(id,0,sizeof(id));memset(secret,0,sizeof(secret));s_cancel=0;state_set(1,"CONTACTING GOOGLE","","");
 if(scePthreadCreate(&s_thread,NULL,worker,NULL,"stb_oauth")!=0){state_set(-1,"OAUTH THREAD START FAILED","","");return -1;}s_thread_started=1;return 0;
}


int smarttube_oauth_access_token(char *out,size_t out_cap){
 struct token_work {
  char token_json[8192],access[4096],refresh[4096],id[512],secret[512];
  char form[FORM_CAP],resp[RESP_CAP];
 } *w;
 FILE *f;size_t got=0,n=0;int expires=0,status=0,rc=-1;
 long long saved_at=0;time_t now;
 if(!out||out_cap<2)return -1;
 out[0]=0;
 w=(struct token_work *)calloc(1,sizeof(*w));
 if(!w){smarttube_boot_log("[OAUTH] access-token workspace allocation failed");return -1;}
 f=fopen(TOK,"rb");if(!f)goto token_done;
 got=fread(w->token_json,1,sizeof(w->token_json)-1,f);
 if(ferror(f)){fclose(f);goto token_done;}fclose(f);
 w->token_json[got]=0;
 if(!json_str(w->token_json,"access_token",w->access,sizeof(w->access))||
    !json_str(w->token_json,"refresh_token",w->refresh,sizeof(w->refresh)))goto token_done;
 expires=json_int(w->token_json,"expires_in",0);
 {const char *p=strstr(w->token_json,"\"saved_at\"");if(p&&(p=strchr(p,':'))!=NULL)saved_at=atoll(p+1);}
 now=time(NULL);
 if(saved_at>0&&expires>60&&now>0&&(long long)now<saved_at+(long long)expires-60){
  if(strlen(w->access)<out_cap){snprintf(out,out_cap,"%s",w->access);rc=0;}
  smarttube_boot_log("[OAUTH] cached access token parsed; no refresh required");
  goto token_done;
 }
 if(!load_config(w->id,sizeof(w->id),w->secret,sizeof(w->secret)))goto token_done;
 w->form[0]=0;
 if(!pair(w->form,sizeof(w->form),"client_id",w->id)||
    !pair(w->form,sizeof(w->form),"refresh_token",w->refresh)||
    !pair(w->form,sizeof(w->form),"grant_type","refresh_token")||
    (w->secret[0]&&!pair(w->form,sizeof(w->form),"client_secret",w->secret)))goto token_done;
 smarttube_boot_log("[OAUTH] refresh-token request begin");
 rc=post("https://oauth2.googleapis.com/token",w->form,w->resp,sizeof(w->resp),&n,&status);
 smarttube_boot_log("[OAUTH] refresh-token result rc=%d http=%d bytes=%u",rc,status,(unsigned)n);
 if(status==400 && n>0) {
  size_t body_len=n<sizeof(w->resp)-1?n:sizeof(w->resp)-1;
  w->resp[body_len]=0;
  smarttube_boot_log("[OAUTH] refresh-token HTTP 400 body_bytes=%u body=%.*s",
                     (unsigned)n,(int)body_len,w->resp);
 }
 if(rc||status!=200||n>=sizeof(w->resp)){rc=-1;goto token_done;}
 w->resp[n]=0;
 smarttube_boot_log("[OAUTH] refresh response terminated; JSON parse begin");
 if(!save_tokens(w->resp)){rc=-1;goto token_done;}
 smarttube_boot_log("[OAUTH] refresh response token persistence complete");
 if(!json_str(w->resp,"access_token",w->access,sizeof(w->access))||
    !w->access[0]||strlen(w->access)>=out_cap){rc=-1;goto token_done;}
 smarttube_boot_log("[OAUTH] refresh response access_token parse complete");
 snprintf(out,out_cap,"%s",w->access);rc=0;
token_done:
 memset(w,0,sizeof(*w));free(w);
 return rc;
}

void smarttube_oauth_shutdown(void){
 if(!s_thread_started)return;
 s_cancel=1;
 (void)scePthreadJoin(s_thread,NULL);
 s_thread_started=0;
}
