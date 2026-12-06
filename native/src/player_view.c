#include "player_view.h"
#include "ps4_http_transport.h"
#include <orbis/libkernel.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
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

/* The callback object is player_view_t: count opens and support both
   packaged /app0 files and remote HTTP sources. */
static int32_t avplayer_open_file(void *object,const char *name) {
    player_view_t *v=(player_view_t *)object;
    int32_t rc=-1;
    if(!v) return -1;
    v->file_open_calls++;
    v->file_open_error=0;
    if(!name) goto done;
    if(strncmp(name,"http://",7)==0 || strncmp(name,"https://",8)==0) {
        rc=smarttube_avplayer_http_open(&v->http_file,name);
        if(rc==0) v->file_open_successes++;
        else v->file_open_error=rc;
        goto done;
    }
    if(strncmp(name,"/app0/",6)!=0) { v->file_open_error=-1; goto done; }
    v->local_file=(void *)fopen(name,"rb");
    if(!v->local_file) { v->file_open_error=-1; goto done; }
    v->file_open_successes++;
    rc=0;
done:
    v->file_open_last_return=rc;
    return rc;
}
static int32_t avplayer_close_file(void *object) {
    player_view_t *v=(player_view_t *)object;
    int32_t rc=0;
    if(!v) return -1;
    v->file_close_calls++;
    if(v->local_file) { rc=fclose((FILE *)v->local_file); v->local_file=NULL; }
    { int32_t http_rc=smarttube_avplayer_http_close(&v->http_file); if(rc==0) rc=http_rc; }
    v->file_close_last_return=rc;
    return rc;
}
static int32_t avplayer_read_offset_file(void *object,uint8_t *buffer,uint64_t offset,uint32_t length) {
    player_view_t *v=(player_view_t *)object;
    int32_t rc=-1;
    if(!v) return -1;
    v->file_read_calls++;
    v->file_read_last_offset=offset;
    v->file_read_last_length=length;
    if(!buffer) goto done;
    if(v->local_file) {
        FILE *fp=(FILE *)v->local_file;
        if(fseeko(fp,(off_t)offset,SEEK_SET)!=0) goto done;
        rc=(int32_t)fread(buffer,1,(size_t)length,fp);
    } else {
        rc=smarttube_avplayer_http_read(&v->http_file,buffer,offset,length);
    }
done:
    v->file_read_last_return=rc;
    return rc;
}
static uint64_t avplayer_size_file(void *object) {
    player_view_t *v=(player_view_t *)object;
    uint64_t size=0;
    if(!v) return 0;
    v->file_size_calls++;
    if(v->local_file) {
        FILE *fp=(FILE *)v->local_file; off_t end;
        if(fseeko(fp,0,SEEK_END)!=0) goto done;
        end=ftello(fp);
        if(end<0 || fseeko(fp,0,SEEK_SET)!=0) goto done;
        size=(uint64_t)end;
    } else {
        size=smarttube_avplayer_http_size(&v->http_file);
    }
done:
    v->file_size_last_return=size;
    return size;
}

/* Called by AvPlayer's controller/event thread. Never block, allocate,
   print, or dereference event_data here: its payload ABI is event-specific.
   Publish each event into a fixed-size ring for the main-thread HUD. */
static void avplayer_event_callback(void *object,int32_t event_id,
                                    int32_t source_id,void *event_data) {
    player_view_t *v=(player_view_t *)object;
    uint32_t sequence;
    player_event_record_t *record;
    if(!v) return;
    sequence=__atomic_add_fetch(&v->event_log_sequence,1u,__ATOMIC_RELAXED);
    record=&v->event_log[(sequence-1u)%PLAYER_EVENT_LOG_CAPACITY];
    __atomic_store_n(&record->event_id,event_id,__ATOMIC_RELAXED);
    __atomic_store_n(&record->source_id,source_id,__ATOMIC_RELAXED);
    __atomic_store_n(&record->payload_address,(uintptr_t)event_data,__ATOMIC_RELAXED);
    __atomic_store_n(&record->sequence,sequence,__ATOMIC_RELEASE);
    __atomic_store_n(&v->last_event_id,event_id,__ATOMIC_RELAXED);
    __atomic_store_n(&v->last_event_source_id,source_id,__ATOMIC_RELAXED);
    __atomic_store_n(&v->last_event_payload_address,(uintptr_t)event_data,__ATOMIC_RELAXED);
    __atomic_add_fetch(&v->event_count,1u,__ATOMIC_RELAXED);
    if(event_id==0x02) __atomic_add_fetch(&v->ready_event_count,1u,__ATOMIC_RELEASE);
}

static int resolve_symbol(uint32_t id,const char *name,void **out) {
    *out=NULL; return sceKernelDlsym((int)id,name,out);
}
static int player_view_start_internal(player_view_t *v,const char *url,int with_file_callbacks) {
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
    /* Optional probe exports: the HUD remains usable if a symbol is absent. */
    (void)resolve_symbol(v->module_id,"sceAvPlayerGetVideoData",(void **)&v->get_video_data_fn);
    (void)resolve_symbol(v->module_id,"sceAvPlayerGetVideoDataEx",(void **)&v->get_video_data_ex_fn);
    (void)resolve_symbol(v->module_id,"sceAvPlayerGetAudioData",(void **)&v->get_audio_data_fn);
    memset(&data,0,sizeof(data));
    data.memory_replacement.object=NULL;
    data.memory_replacement.allocate=avplayer_allocate;
    data.memory_replacement.deallocate=avplayer_deallocate;
    data.memory_replacement.allocate_texture=avplayer_allocate_texture;
    data.memory_replacement.deallocate_texture=avplayer_deallocate_texture;
    v->direct_path_mode=with_file_callbacks?0:1;
    if(with_file_callbacks) {
        data.file_replacement.object=v;
        data.file_replacement.open=avplayer_open_file;
        data.file_replacement.close=avplayer_close_file;
        data.file_replacement.read_offset=avplayer_read_offset_file;
        data.file_replacement.size=avplayer_size_file;
    }
    data.event_replacement.object=v;
    data.event_replacement.callback=avplayer_event_callback;
    /* Debug level 3 is the All level in both ABI reference definitions. */
    data.debug_level=3;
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
    v->add_source_error=rc;
    if(rc<0) {
        v->last_error=rc;
        snprintf(v->status,sizeof(v->status),"ADD SOURCE ERROR: %d (HANDLE RETAINED)",rc);
        return rc;
    }
    v->source_added=1;
    v->start_fn=start_fn;
    /* AddSource queues source discovery on AvPlayer's controller thread.
       Wait up to 3 seconds for STATE_READY (0x02) before Start. If firmware
       never emits READY, leave the handle and event log intact so Triangle
       can retry after a late event rather than issuing a premature Start. */
    for(v->ready_wait_ms=0;v->ready_wait_ms<3000u;v->ready_wait_ms+=10u) {
        if(__atomic_load_n(&v->ready_event_count,__ATOMIC_ACQUIRE)>0u) break;
        sceKernelUsleep(10000);
    }
    if(__atomic_load_n(&v->ready_event_count,__ATOMIC_ACQUIRE)==0u) {
        v->ready_wait_timed_out=1;
        snprintf(v->status,sizeof(v->status),"READY EVENT TIMEOUT - START SKIPPED");
        return -2;
    }
    return player_view_start_if_ready(v);
fail_symbol:
    v->last_error=rc; snprintf(v->status,sizeof(v->status),"SYMBOL LOOKUP ERROR: %d",rc); return rc<0?rc:-1;
}
int player_view_start(player_view_t *v,const char *url) {
    return player_view_start_internal(v,url,1);
}
int player_view_start_if_ready(player_view_t *v) {
    int32_t rc;
    if(!v || !v->handle || !v->source_added || !v->start_fn) return -1;
    /* Triangle is also polled after successful startup; never call Start twice. */
    if(v->active) return 0;
    if(__atomic_load_n(&v->ready_event_count,__ATOMIC_ACQUIRE)==0u) {
        v->ready_wait_timed_out=1;
        snprintf(v->status,sizeof(v->status),"WAITING FOR READY EVENT (0x02)");
        return -2;
    }
    v->ready_wait_timed_out=0;
    v->start_called=1;
    rc=v->start_fn(v->handle);
    v->start_error=rc;
    if(rc<0) {
        v->last_error=rc;
        snprintf(v->status,sizeof(v->status),"PLAYER START ERROR: %d (READY SEEN)",rc);
        return rc;
    }
    v->active=1;
    snprintf(v->status,sizeof(v->status),"READY RECEIVED - SOURCE STARTED");
    return 0;
}
void player_view_poll_probe(player_view_t *v) {
    if(!v || !v->active || !v->handle) return;
    if(v->get_video_data_ex_fn) {
        SceAvPlayerFrameInfoEx frame;
        memset(&frame,0,sizeof(frame));
        v->video_ex_probe_calls++;
        if(v->get_video_data_ex_fn(v->handle,&frame)) {
            uint32_t i;
            const SceAvPlayerVideoEx *video=&frame.details.video;
            v->video_ex_probe_frames++;
            v->probe_video_is_ex=1;
            v->probe_width=video->width;
            v->probe_height=video->height;
            v->probe_pitch=video->pitch;
            v->probe_video_timestamp=frame.timeStamp;
            v->probe_luma_bit_depth=video->luma_bit_depth;
            v->probe_chroma_bit_depth=video->chroma_bit_depth;
            v->probe_video_plane_offset=(uint64_t)video->pitch*(uint64_t)video->height;
            v->probe_video_bytes_count=0;
            /* Only sample the first 16 bytes. Plane offsets are candidates,
               never dereferenced until allocation size/layout are verified. */
            if(frame.pData && video->width>0 && video->width<=4096 &&
               video->height>0 && video->height<=4096 &&
               video->pitch>=video->width && video->pitch<=16384) for(i=0;i<16;i++) {
                v->probe_video_bytes[i]=frame.pData[i];
                v->probe_video_bytes_count++;
            }
        }
    } else if(v->get_video_data_fn) {
        SceAvPlayerFrameInfo frame;
        memset(&frame,0,sizeof(frame));
        v->video_probe_calls++;
        if(v->get_video_data_fn(v->handle,&frame)) {
            uint32_t i;
            v->video_probe_frames++;
            v->probe_video_is_ex=0;
            v->probe_width=frame.details.video.width;
            v->probe_height=frame.details.video.height;
            v->probe_pitch=0;
            v->probe_video_timestamp=frame.timeStamp;
            v->probe_luma_bit_depth=0;
            v->probe_chroma_bit_depth=0;
            v->probe_video_plane_offset=(uint64_t)frame.details.video.width*(uint64_t)frame.details.video.height;
            v->probe_video_bytes_count=0;
            if(frame.pData && frame.details.video.width>0 && frame.details.video.width<=4096 &&
               frame.details.video.height>0 && frame.details.video.height<=4096) for(i=0;i<16;i++) {
                v->probe_video_bytes[i]=frame.pData[i];
                v->probe_video_bytes_count++;
            }
        }
    }
    if(v->get_audio_data_fn) {
        SceAvPlayerFrameInfo frame;
        memset(&frame,0,sizeof(frame));
        v->audio_probe_calls++;
        if(v->get_audio_data_fn(v->handle,&frame)) {
            v->audio_probe_frames++;
            v->probe_audio_channels=frame.details.audio.channel_count;
            v->probe_audio_sample_rate=frame.details.audio.sample_rate;
            v->probe_audio_size=frame.details.audio.size;
        }
    }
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
    if(v->local_file) { (void)fclose((FILE *)v->local_file); v->local_file=NULL; }
    (void)smarttube_avplayer_http_close(&v->http_file);
    v->handle=0; v->active=0; v->visible=0; v->paused=0;
}
