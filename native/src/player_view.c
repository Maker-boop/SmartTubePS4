#include "player_view.h"
#include "ps4_http_transport.h"
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* OpenOrbis v0.5.1 omits the AV Player ID from Sysmodule.h.
   Keep the ABI argument as the SDK's underlying unsigned 16-bit ID. */
#define ORBIS_SYSMODULE_AV_PLAYER 0x00A5u
extern int sceSysmoduleLoadModule(uint16_t id);

typedef SceAvPlayerHandle (*av_init_fn)(SceAvPlayerInitData *);
typedef int32_t (*av_add_source_fn)(SceAvPlayerHandle,const char *);
typedef int32_t (*av_start_fn)(SceAvPlayerHandle);
/* AvPlayer requires all four allocator callbacks. Keep the allocation
   alignment requested by the decoder/texture pipeline; FreeBSD's POSIX
   allocator is available in the OpenOrbis userland. */
static void *avplayer_allocate(void *object,uint32_t alignment,uint32_t size) {
    void *memory=NULL;
    size_t a=(size_t)alignment;
    (void)object;
    if(size==0) return NULL;
    if(a<sizeof(void *)) a=sizeof(void *);
    if((a&(a-1u))!=0u) return NULL;
    if(posix_memalign(&memory,a,(size_t)size)!=0) return NULL;
    return memory;
}
static void avplayer_deallocate(void *object,void *memory) {
    (void)object;
    free(memory);
}
static void *avplayer_allocate_texture(void *object,uint32_t alignment,uint32_t size) {
    return avplayer_allocate(object,alignment,size);
}
static void avplayer_deallocate_texture(void *object,void *memory) {
    avplayer_deallocate(object,memory);
}

/* SceAvPlayer fileReplacement callbacks. The opaque object points at the
   player-owned HTTP file state; each read issues an independent byte range. */
static int32_t avplayer_open_file(void *object,const char *name) {
    return smarttube_avplayer_http_open((smarttube_avplayer_http_file_t *)object,name);
}
static int32_t avplayer_close_file(void *object) {
    return smarttube_avplayer_http_close((smarttube_avplayer_http_file_t *)object);
}
static int32_t avplayer_read_offset_file(void *object,uint8_t *buffer,
                                         uint64_t offset,uint32_t length) {
    return smarttube_avplayer_http_read((smarttube_avplayer_http_file_t *)object,
                                        buffer,offset,length);
}
static uint64_t avplayer_size_file(void *object) {
    return smarttube_avplayer_http_size((const smarttube_avplayer_http_file_t *)object);
}

static int resolve_symbol(uint32_t id,const char *name,void **out) {
    *out=NULL; return sceKernelDlsym((int)id,name,out);
}
int player_view_start(player_view_t *v,const char *url) {
    SceAvPlayerInitData data; av_init_fn init_fn=NULL;
    av_add_source_fn add_fn=NULL; av_start_fn start_fn=NULL; int rc;
    if(!v||!url)return -1;
    memset(v,0,sizeof(*v)); v->visible=1;
    snprintf(v->status,sizeof(v->status),"LOADING AVPLAYER MODULE");
    rc=sceSysmoduleLoadModule((uint16_t)ORBIS_SYSMODULE_AV_PLAYER);
    if(rc<0) { v->last_error=rc; snprintf(v->status,sizeof(v->status),"SYSMODULE LOAD ERROR: %d",rc); return rc; }
    {
        OrbisKernelModule modules[128];
        size_t count=0,i;
        int found=0;
        /* v0.5.1 declares these enumeration helpers as void. Their output
           parameters carry the results; do not inspect a nonexistent return. */
        sceKernelGetModuleList(modules,sizeof(modules),&count);
        if(count>sizeof(modules)/sizeof(modules[0])) count=sizeof(modules)/sizeof(modules[0]);
        for(i=0;i<count;i++) {
            OrbisKernelModuleInfo info;
            memset(&info,0,sizeof(info)); info.size=sizeof(info);
            sceKernelGetModuleInfo(modules[i],&info);
            if(strcmp(info.name,"libSceAvPlayer.sprx")==0 ||
               strcmp(info.name,"libSceAvPlayer")==0) {
                v->module_id=modules[i]; found=1; break;
            }
        }
        if(!found) { v->last_error=-1; snprintf(v->status,sizeof(v->status),"AVPLAYER MODULE NOT IN MODULE LIST"); return -1; }
    }
    rc=resolve_symbol(v->module_id,"sceAvPlayerInit",(void **)&init_fn); if(rc<0||!init_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerAddSource",(void **)&add_fn); if(rc<0||!add_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerStart",(void **)&start_fn); if(rc<0||!start_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerPause",(void **)&v->pause_fn); if(rc<0||!v->pause_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerResume",(void **)&v->resume_fn); if(rc<0||!v->resume_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerJumpToTime",(void **)&v->jump_fn); if(rc<0||!v->jump_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerCurrentTime",(void **)&v->current_time_fn); if(rc<0||!v->current_time_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerStop",(void **)&v->stop_fn); if(rc<0||!v->stop_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerClose",(void **)&v->close_fn); if(rc<0||!v->close_fn)goto fail_symbol;
    memset(&data,0,sizeof(data));
    data.memory_replacement.object=NULL;
    data.memory_replacement.allocate=avplayer_allocate;
    data.memory_replacement.deallocate=avplayer_deallocate;
    data.memory_replacement.allocate_texture=avplayer_allocate_texture;
    data.memory_replacement.deallocate_texture=avplayer_deallocate_texture;
    data.file_replacement.object=&v->http_file;
    data.file_replacement.open=avplayer_open_file;
    data.file_replacement.close=avplayer_close_file;
    data.file_replacement.read_offset=avplayer_read_offset_file;
    data.file_replacement.size=avplayer_size_file;
    data.num_output_video_framebuffers=3;
    data.auto_start=0;
    /* sceAvPlayerInit returns the opaque handle itself; NULL is failure.
       It does not return an integer status code plus an output handle. */
    v->handle=init_fn(&data);
    if(v->handle==0) {
        v->last_error=-1;
        snprintf(v->status,sizeof(v->status),
                 "AVPLAYER INIT RETURNED NULL (ALLOCATOR / INIT FAILURE)");
        return -1;
    }
    rc=add_fn(v->handle,url);
    if(rc<0) {
        v->last_error=rc;
        snprintf(v->status,sizeof(v->status),"ADD SOURCE ERROR: %d (HANDLE RETAINED)",rc);
        return rc;
    }
    rc=start_fn(v->handle);
    if(rc<0) {
        v->last_error=rc;
        snprintf(v->status,sizeof(v->status),"PLAYER START ERROR: %d (HANDLE RETAINED)",rc);
        return rc;
    }
    v->active=1; snprintf(v->status,sizeof(v->status),"SOURCE STARTED - OUTPUT NOT WIRED"); return 0;
fail_symbol:
    v->last_error=rc; snprintf(v->status,sizeof(v->status),"SYMBOL LOOKUP ERROR: %d",rc); return rc<0?rc:-1;
}
int player_view_toggle_pause(player_view_t *v) {
    int rc; if(!v||!v->active)return -1;
    rc=v->paused?v->resume_fn(v->handle):v->pause_fn(v->handle);
    if(rc==0) { v->paused=!v->paused; snprintf(v->status,sizeof(v->status),"%s",v->paused?"PAUSED":"PLAYING - OUTPUT NOT WIRED"); }
    else { v->last_error=rc; snprintf(v->status,sizeof(v->status),"PAUSE / RESUME ERROR: %d",rc); }
    return rc;
}
int player_view_seek(player_view_t *v,int64_t delta) {
    uint64_t now,target; int rc; if(!v||!v->active)return -1; now=player_view_current_time(v);
    if(delta<0) { uint64_t n=(uint64_t)(-delta); target=now>n?now-n:0; } else target=now+(uint64_t)delta;
    rc=v->jump_fn(v->handle,target); if(rc<0) { v->last_error=rc; snprintf(v->status,sizeof(v->status),"SEEK ERROR: %d",rc); } return rc;
}
uint64_t player_view_current_time(const player_view_t *v) { return v&&v->active&&v->current_time_fn?v->current_time_fn(v->handle):0; }
const char *player_view_status(const player_view_t *v) { return v&&v->status[0]?v->status:"PLAYER NOT STARTED"; }
void player_view_stop(player_view_t *v) {
    if(!v)return; if(v->handle) { if(v->stop_fn)(void)v->stop_fn(v->handle); if(v->close_fn)(void)v->close_fn(v->handle); }
    (void)smarttube_avplayer_http_close(&v->http_file);
    v->handle=0; v->active=0; v->visible=0; v->paused=0;
}
