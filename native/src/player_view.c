#include "player_view.h"
#include "ps4_http_transport.h"
#include "boot_log.h"
#include <orbis/libkernel.h>
#include <orbis/AudioOut.h>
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
typedef int32_t (*av_stream_count_fn)(SceAvPlayerHandle);
typedef int32_t (*av_enable_stream_fn)(SceAvPlayerHandle,uint32_t);
typedef int32_t (*av_get_stream_info_fn)(SceAvPlayerHandle,uint32_t,SceAvPlayerStreamInfo *);
/* AvPlayer requires all four allocator callbacks. Keep the allocation
   alignment requested by the decoder/texture pipeline; FreeBSD's POSIX
   allocator is available in the OpenOrbis userland. */
/* AvPlayer state values: 1=STOPPED, 2=READY, 3=PLAYING, 4=PAUSED.
   Unknown values are retained verbatim rather than guessing payload layout. */
#define SCE_AVPLAYER_STATE_READY 2
#define AVPLAYER_READY_TIMEOUT_US 15000000u

static void avplayer_event_callback(void *object,int32_t event,
                                    int32_t source_id,void *event_data) {
    smarttube_boot_log("[AVPLAYER CALLBACK] eventCallback ENTER object=%p event=0x%X source=%d data=%p",object,(unsigned)event,source_id,event_data);
    fflush(stderr);
    player_view_t *v=(player_view_t *)object;
    if(!v) { smarttube_boot_log("[AVPLAYER CALLBACK] eventCallback EXIT null object"); fflush(stderr); return; }
    {
        uint32_t count=__atomic_add_fetch(&v->event_count,1,__ATOMIC_RELAXED);
        __atomic_store_n(&v->event_last,event,__ATOMIC_RELAXED);
        __atomic_store_n(&v->event_source_last,source_id,__ATOMIC_RELAXED);
        __atomic_store_n(&v->event_data_last,(uintptr_t)event_data,__ATOMIC_RELAXED);
        if(event==SCE_AVPLAYER_STATE_READY)
            __atomic_store_n(&v->event_ready,1,__ATOMIC_RELEASE);
        smarttube_boot_log("[AVPLAYER] event=0x%X source=%d count=%u",(unsigned)event,count);
    }
    /* 0x20 warning, 0x30 encryption, 0x40 DRM error and any future
       extended event are surfaced as warning/error events on the HUD. */
    if(event>=0x20) (void)__atomic_add_fetch(&v->event_error_count,1,__ATOMIC_RELAXED);
    fprintf(stderr,"[AVPLAYER EVENT] event=0x%X source=%d data=%p count=%u\n",
            (unsigned)event,source_id,event_data,__atomic_load_n(&v->event_count,__ATOMIC_RELAXED));
    fflush(stderr);
    smarttube_boot_log("[AVPLAYER CALLBACK] eventCallback EXIT event=0x%X source=%d count=%u",
        (unsigned)event,source_id,__atomic_load_n(&v->event_count,__ATOMIC_RELAXED));
    fflush(stderr);
}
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
   packaged /app0 files and remote HTTP sources.
   The callback ABI returns an int32 token directly (there is no out-parameter):
   nonnegative means open succeeded, with 0 a valid token; negative means error. */
static int32_t avplayer_open_file(void *object,const char *name) {
    smarttube_boot_log("[AVPLAYER CALLBACK] openFile ENTER object=%p name=%s",object,name?name:"(null)");
    fflush(stderr);
    player_view_t *v=(player_view_t *)object;
    int32_t rc=-1;
    if(!v) { smarttube_boot_log("[AVPLAYER CALLBACK] openFile EXIT null object rc=-1"); fflush(stderr); return -1; }
    (void)__atomic_add_fetch(&v->file_open_calls,1,__ATOMIC_RELAXED);
    v->file_open_error=0;
    if(!name) goto done;
    /* Remote streams are exposed to AvPlayer as short virtual paths. The
       signed URL stays in this player context and is opened only by our
       fileReplacement callback, avoiding libSceAvPlayer's native URL path. */
    if(v->source_name[0] && strcmp(name,v->source_name)==0) {
        if(!v->stream_url[0]) { v->file_open_error=-2; goto done; }
        smarttube_boot_log("[AVPLAYER CALLBACK] openFile HTTP probe begin url_bytes=%u",(unsigned)strlen(v->stream_url)); fflush(stderr);
        rc=smarttube_avplayer_http_open(&v->http_file,v->stream_url);
        smarttube_boot_log("[AVPLAYER CALLBACK] openFile HTTP open returned rc=%d opened=%d size=%llu url_bytes=%u",
            rc,v->http_file.opened,(unsigned long long)v->http_file.size,(unsigned)strlen(v->http_file.url)); fflush(stderr);
        if(rc==0) (void)__atomic_add_fetch(&v->file_open_successes,1,__ATOMIC_RELAXED);
        else v->file_open_error=rc;
        goto done;
    }
    if(strncmp(name,"/app0/",6)!=0) { v->file_open_error=-1; goto done; }
    v->local_file=(void *)fopen(name,"rb");
    if(!v->local_file) { v->file_open_error=-1; goto done; }
    (void)__atomic_add_fetch(&v->file_open_successes,1,__ATOMIC_RELAXED);
    rc=0;
done:
    __atomic_store_n(&v->file_open_last_return,rc,__ATOMIC_RELEASE);
    smarttube_boot_log("[AVPLAYER CALLBACK] openFile EXIT rc=%d error=%d opened=%d size=%llu local_file=%p",
        rc,v->file_open_error,v->http_file.opened,(unsigned long long)v->http_file.size,v->local_file);
    fflush(stderr);
    return rc;
}
static int32_t avplayer_close_file(void *object) {
    smarttube_boot_log("[AVPLAYER CALLBACK] closeFile ENTER object=%p",object); fflush(stderr);
    player_view_t *v=(player_view_t *)object;
    int32_t rc=0;
    if(!v) { smarttube_boot_log("[AVPLAYER CALLBACK] closeFile EXIT null object rc=-1"); fflush(stderr); return -1; }
    (void)__atomic_add_fetch(&v->file_close_calls,1,__ATOMIC_RELAXED);
    if(v->local_file) { rc=fclose((FILE *)v->local_file); v->local_file=NULL; }
    { int32_t http_rc=smarttube_avplayer_http_close(&v->http_file); if(rc==0) rc=http_rc; }
    __atomic_store_n(&v->file_close_last_return,rc,__ATOMIC_RELEASE);
    smarttube_boot_log("[AVPLAYER CALLBACK] closeFile EXIT rc=%d local_file=%p http_opened=%d",
        rc,v->local_file,v->http_file.opened);
    fflush(stderr);
    return rc;
}
static int32_t avplayer_read_offset_file(void *object,uint8_t *buffer,uint64_t offset,uint32_t length) {
    smarttube_boot_log("[AVPLAYER CALLBACK] readOffsetFile ENTER object=%p buffer=%p offset=%llu length=%u",object,buffer,(unsigned long long)offset,length); fflush(stderr);
    player_view_t *v=(player_view_t *)object;
    int32_t rc=-1;
    if(!v) { smarttube_boot_log("[AVPLAYER CALLBACK] readOffsetFile EXIT null object rc=-1"); fflush(stderr); return -1; }
    (void)__atomic_add_fetch(&v->file_read_calls,1,__ATOMIC_RELAXED);
    __atomic_store_n(&v->file_read_last_offset,offset,__ATOMIC_RELAXED);
    __atomic_store_n(&v->file_read_last_length,length,__ATOMIC_RELAXED);
    if(!buffer) goto done;
    if(length==0) { rc=0; goto done; }
    if(length>(uint32_t)INT32_MAX) goto done;
    if(v->local_file) {
        FILE *fp=(FILE *)v->local_file;
        if(offset>(uint64_t)INT64_MAX || fseeko(fp,(off_t)offset,SEEK_SET)!=0) goto done;
        rc=(int32_t)fread(buffer,1,(size_t)length,fp);
        if(ferror(fp)) rc=-1;
    } else {
        rc=smarttube_avplayer_http_read(&v->http_file,buffer,offset,length);
    }
done:
    __atomic_store_n(&v->file_read_last_return,rc,__ATOMIC_RELEASE);
    smarttube_boot_log("[AVPLAYER CALLBACK] readOffsetFile EXIT rc=%d offset=%llu length=%u opened=%d size=%llu",
        rc,(unsigned long long)offset,length,v->http_file.opened,(unsigned long long)v->http_file.size);
    fflush(stderr);
    return rc;
}
static uint64_t avplayer_size_file(void *object) {
    smarttube_boot_log("[AVPLAYER CALLBACK] sizeFile ENTER object=%p",object); fflush(stderr);
    player_view_t *v=(player_view_t *)object;
    uint64_t size=0;
    if(!v) { smarttube_boot_log("[AVPLAYER CALLBACK] sizeFile EXIT null object size=0"); fflush(stderr); return 0; }
    (void)__atomic_add_fetch(&v->file_size_calls,1,__ATOMIC_RELAXED);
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
    __atomic_store_n(&v->file_size_last_return,size,__ATOMIC_RELEASE);
    smarttube_boot_log("[AVPLAYER CALLBACK] sizeFile EXIT size=%llu opened=%d local_file=%p",
        (unsigned long long)size,v->http_file.opened,v->local_file);
    fflush(stderr);
    return size;
}

#define AUDIO_GRAIN_FRAMES 256u
#define AUDIO_OUTPUT_RATE 48000u
#define AUDIO_OUTPUT_CHANNELS 2u
#define AUDIO_INIT_ALREADY 0x8026000Eu

static int16_t clamp_s16(int32_t v) {
    if(v>32767)return 32767;
    if(v< -32768)return -32768;
    return (int16_t)v;
}
static void *avplayer_audio_worker(void *arg) {
    player_view_t *v=(player_view_t *)arg;
    int16_t pending[AUDIO_GRAIN_FRAMES*AUDIO_OUTPUT_CHANNELS];
    uint32_t pending_frames=0;
    while(v && __atomic_load_n(&v->audio_running,__ATOMIC_ACQUIRE)) {
        SceAvPlayerFrameInfo frame;
        uint32_t channels,rate,input_frames,output_frames,i;
        const int16_t *input;
        memset(&frame,0,sizeof(frame));
        if(!v->get_audio_data_fn || !v->get_audio_data_fn(v->handle,&frame) ||
           !frame.pData || frame.details.audio.size<4u) {
            sceKernelUsleep(1000);
            continue;
        }
        (void)__atomic_add_fetch(&v->audio_probe_calls,1,__ATOMIC_RELAXED);
        (void)__atomic_add_fetch(&v->audio_probe_frames,1,__ATOMIC_RELAXED);
        channels=frame.details.audio.channel_count;
        rate=frame.details.audio.sample_rate;
        __atomic_store_n(&v->probe_audio_channels,channels,__ATOMIC_RELAXED);
        __atomic_store_n(&v->probe_audio_sample_rate,rate,__ATOMIC_RELAXED);
        __atomic_store_n(&v->probe_audio_size,frame.details.audio.size,__ATOMIC_RELEASE);
        if(channels==0||channels>8||rate<8000||rate>96000) {
            __atomic_store_n(&v->audio_error,-2,__ATOMIC_RELEASE);
            continue;
        }
        input=(const int16_t *)frame.pData;
        input_frames=frame.details.audio.size/(channels*sizeof(int16_t));
        if(input_frames==0||input_frames>8192u) { __atomic_store_n(&v->audio_error,-3,__ATOMIC_RELEASE); continue; }
        output_frames=(uint32_t)(((uint64_t)input_frames*AUDIO_OUTPUT_RATE+rate/2u)/rate);
        if(output_frames==0||output_frames>12288u) { __atomic_store_n(&v->audio_error,-4,__ATOMIC_RELEASE); continue; }
        for(i=0;i<output_frames;i++) {
            uint64_t pos=(uint64_t)i*rate;
            uint32_t a=(uint32_t)(pos/AUDIO_OUTPUT_RATE);
            uint32_t frac=(uint32_t)(pos%AUDIO_OUTPUT_RATE);
            uint32_t b=a+1<input_frames?a+1:a;
            uint32_t l0=(uint32_t)(a*channels);
            uint32_t l1=(uint32_t)(b*channels);
            int32_t left0=input[l0],left1=input[l1];
            int32_t right0=channels==1?left0:input[l0+1];
            int32_t right1=channels==1?left1:input[l1+1];
            int32_t left=(int32_t)(((int64_t)left0*(AUDIO_OUTPUT_RATE-frac)+(int64_t)left1*frac)/AUDIO_OUTPUT_RATE);
            int32_t right=(int32_t)(((int64_t)right0*(AUDIO_OUTPUT_RATE-frac)+(int64_t)right1*frac)/AUDIO_OUTPUT_RATE);
            pending[pending_frames*2]=clamp_s16(left);
            pending[pending_frames*2+1]=clamp_s16(right);
            pending_frames++;
            if(pending_frames==AUDIO_GRAIN_FRAMES) {
                if(__atomic_load_n(&v->audio_running,__ATOMIC_ACQUIRE) && v->audio_output_handle>=0) {
                    int rc=sceAudioOutOutput(v->audio_output_handle,pending);
                    if(rc<0) {
                        __atomic_store_n(&v->audio_error,rc,__ATOMIC_RELEASE);
                        smarttube_boot_log("[AVPLAYER] AudioOutOutput rc=%d",rc);
                        __atomic_store_n(&v->audio_running,0,__ATOMIC_RELEASE);
                        break;
                    }
                    (void)__atomic_add_fetch(&v->audio_output_frames,AUDIO_GRAIN_FRAMES,__ATOMIC_RELAXED);
                }
                pending_frames=0;
            }
            if(!__atomic_load_n(&v->audio_running,__ATOMIC_ACQUIRE))break;
        }
    }
    return NULL;
}
static void avplayer_audio_start(player_view_t *v) {
    int32_t rc;
    if(!v)return;
    if(!v->get_audio_data_fn) {
        __atomic_store_n(&v->audio_error,-1,__ATOMIC_RELEASE);
        smarttube_boot_log("[AVPLAYER] GetAudioData symbol unavailable");
        return;
    }
    rc=sceAudioOutInit();
    if(rc<0 && (uint32_t)rc!=AUDIO_INIT_ALREADY) { __atomic_store_n(&v->audio_error,rc,__ATOMIC_RELEASE); return; }
    v->audio_output_handle=sceAudioOutOpen(0xff,ORBIS_AUDIO_OUT_PORT_TYPE_MAIN,0,
                                           AUDIO_GRAIN_FRAMES,AUDIO_OUTPUT_RATE,
                                           ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    if(v->audio_output_handle<0) {
        __atomic_store_n(&v->audio_error,v->audio_output_handle,__ATOMIC_RELEASE);
        smarttube_boot_log("[AVPLAYER] AudioOutOpen rc=%d",v->audio_output_handle);
        return;
    }
    v->audio_output_opened=1;
    __atomic_store_n(&v->audio_running,1,__ATOMIC_RELEASE);
    rc=scePthreadCreate(&v->audio_thread,NULL,avplayer_audio_worker,v,"stb_av_audio");
    if(rc!=0) {
        __atomic_store_n(&v->audio_running,0,__ATOMIC_RELEASE);
        __atomic_store_n(&v->audio_error,rc,__ATOMIC_RELEASE);
        smarttube_boot_log("[AVPLAYER] audio worker create rc=%d",rc);
        (void)sceAudioOutClose(v->audio_output_handle);
        v->audio_output_handle=-1;
        v->audio_output_opened=0;
        return;
    }
    v->audio_thread_started=1;
}
static void avplayer_audio_stop(player_view_t *v) {
    if(!v)return;
    __atomic_store_n(&v->audio_running,0,__ATOMIC_RELEASE);
    if(v->audio_thread_started) {
        (void)scePthreadJoin(v->audio_thread,NULL);
        v->audio_thread_started=0;
    }
    if(v->audio_output_opened && v->audio_output_handle>=0) {
        (void)sceAudioOutClose(v->audio_output_handle);
        v->audio_output_handle=-1;
        v->audio_output_opened=0;
    }
}
static uint8_t clamp_u8(int value) {
    if(value<0)return 0;
    if(value>255)return 255;
    return (uint8_t)value;
}
static int nv12_to_argb(const uint8_t *src,const SceAvPlayerVideoEx *v,
                        uint32_t *dst,int dw,int dh) {
    uint32_t width=v->width,height=v->height,pitch=v->pitch;
    uint32_t crop_l=v->crop_left,crop_r=v->crop_right;
    uint32_t crop_t=v->crop_top,crop_b=v->crop_bottom;
    uint32_t visible_w,visible_h,aligned_h,y,x;
    uint64_t uv_offset;
    if(!src||!v||!dst||dw<=0||dh<=0||width==0||height==0||
       width>4096||height>4096||(width&1u)||pitch<width||pitch>16384||
       v->luma_bit_depth!=8||v->chroma_bit_depth!=8)return -1;
    if(crop_l+crop_r>=width||crop_t+crop_b>=height)return -1;
    visible_w=width-crop_l-crop_r; visible_h=height-crop_t-crop_b;
    aligned_h=(height+15u)&~15u;
    uv_offset=(uint64_t)pitch*aligned_h;
    if(uv_offset>UINT32_MAX || uv_offset+(uint64_t)pitch*((aligned_h+1u)/2u)>SIZE_MAX)return -1;
    for(y=0;y<(uint32_t)dh;y++) {
        uint32_t sy=crop_t+(uint32_t)(((uint64_t)y*visible_h)/(uint32_t)dh);
        const uint8_t *yp=src+(size_t)sy*pitch;
        const uint8_t *uvp=src+(size_t)uv_offset+(size_t)(sy/2u)*pitch;
        for(x=0;x<(uint32_t)dw;x++) {
            uint32_t sx=crop_l+(uint32_t)(((uint64_t)x*visible_w)/(uint32_t)dw);
            int yy=yp[sx],u=uvp[sx&~1u]-128,vv=uvp[(sx&~1u)+1u]-128;
            int rr,gg,bb;
            if(v->full_range) {
                rr=yy+(359*vv+128)/256;
                gg=yy-(88*u+183*vv+128)/256;
                bb=yy+(454*u+128)/256;
            } else {
                int cc=yy-16;if(cc<0)cc=0;
                rr=(298*cc+409*vv+128)>>8;
                gg=(298*cc-100*u-208*vv+128)>>8;
                bb=(298*cc+516*u+128)>>8;
            }
            dst[(size_t)y*(size_t)dw+x]=0x80000000u|
                ((uint32_t)clamp_u8(rr)<<16)|
                ((uint32_t)clamp_u8(gg)<<8)|clamp_u8(bb);
        }
    }
    return 0;
}
int player_view_render_video(player_view_t *v,uint32_t *rgba,int width,int height) {
    int got=0;
    if(!v||!v->active||!v->handle||!rgba||width<=0||height<=0)return 0;
    player_view_sync(v);
    if(v->get_video_data_ex_fn) {
        SceAvPlayerFrameInfoEx frame;
        memset(&frame,0,sizeof(frame));
        v->video_ex_probe_calls++;
        if(v->get_video_data_ex_fn(v->handle,&frame)) {
            const SceAvPlayerVideoEx *video=&frame.details.video;
            size_t bytes=(size_t)width*(size_t)height*sizeof(uint32_t);
            v->video_ex_probe_frames++;
            v->probe_width=video->width;v->probe_height=video->height;
            v->probe_pitch=video->pitch;v->probe_video_timestamp=frame.timeStamp;
            v->probe_luma_bit_depth=video->luma_bit_depth;
            v->probe_chroma_bit_depth=video->chroma_bit_depth;
            if(!v->last_video_rgba||v->last_video_rgba_bytes!=bytes) {
                free(v->last_video_rgba);
                v->last_video_rgba=(uint32_t *)malloc(bytes);
                v->last_video_rgba_bytes=v->last_video_rgba?bytes:0;
            }
            smarttube_boot_log("[AVPLAYER] video frame metadata w=%u h=%u pitch=%u luma=%u chroma=%u data=%p",video->width,video->height,video->pitch,video->luma_bit_depth,video->chroma_bit_depth,frame.pData);
            if(!frame.pData||!v->last_video_rgba||nv12_to_argb(frame.pData,video,v->last_video_rgba,width,height)<0) {
                v->video_output_error=-1;
            } else {
                v->video_output_error=0;v->last_video_width=(uint32_t)width;
                v->last_video_height=(uint32_t)height;got=1;
            }
        }
    } else if(v->get_video_data_fn) {
        SceAvPlayerFrameInfo frame;
        SceAvPlayerVideoEx video;
        size_t bytes=(size_t)width*(size_t)height*sizeof(uint32_t);
        memset(&frame,0,sizeof(frame));
        memset(&video,0,sizeof(video));
        v->video_probe_calls++;
        if(v->get_video_data_fn(v->handle,&frame)) {
            video.width=frame.details.video.width;
            video.height=frame.details.video.height;
            video.pitch=(video.width+63u)&~63u;
            video.luma_bit_depth=8;video.chroma_bit_depth=8;
            v->video_probe_frames++;
            v->probe_width=video.width;v->probe_height=video.height;
            v->probe_pitch=video.pitch;v->probe_video_timestamp=frame.timeStamp;
            if(!v->last_video_rgba||v->last_video_rgba_bytes!=bytes) {
                free(v->last_video_rgba);
                v->last_video_rgba=(uint32_t *)malloc(bytes);
                v->last_video_rgba_bytes=v->last_video_rgba?bytes:0;
            }
            if(!v->last_video_rgba||nv12_to_argb(frame.pData,&video,v->last_video_rgba,width,height)<0)
                v->video_output_error=-1;
            else {
                v->video_output_error=0;v->last_video_width=(uint32_t)width;
                v->last_video_height=(uint32_t)height;got=1;
            }
        }
    }
    if(v->last_video_rgba && v->last_video_rgba_bytes==(size_t)width*(size_t)height*sizeof(uint32_t)) {
        memcpy(rgba,v->last_video_rgba,v->last_video_rgba_bytes);
        return 1;
    }
    (void)got;
    return 0;
}

static int resolve_symbol(uint32_t id,const char *name,void **out) {
    *out=NULL; return sceKernelDlsym((int)id,name,out);
}
static int player_view_activate(player_view_t *v,int enable_audio_output) {
    int rc;
    if(!v||!v->handle||!v->start_fn||
       !__atomic_load_n(&v->event_ready,__ATOMIC_ACQUIRE)) return -1;
    v->start_called=1;
    rc=v->start_fn(v->handle);
    v->start_error=rc;
    smarttube_boot_log("[AVPLAYER] Start rc=%d handle=%p enable_audio=%d",rc,
                       (void *)v->handle,enable_audio_output);
    if(rc<0) {
        v->last_error=rc;
        snprintf(v->status,sizeof(v->status),"PLAYER START ERROR: %d (HANDLE RETAINED)",rc);
        return rc;
    }
    v->active=1;
    smarttube_boot_log("[AVPLAYER] Start succeeded; VideoOut frame polling armed handle=%p",(void *)v->handle);
    if(enable_audio_output) {
        avplayer_audio_start(v);
        smarttube_boot_log("[AVPLAYER] Start succeeded; AudioOut worker armed handle=%p thread=%d",
            (void *)v->handle,v->audio_thread_started);
    }
    if(enable_audio_output && __atomic_load_n(&v->audio_error,__ATOMIC_ACQUIRE))
        snprintf(v->status,sizeof(v->status),"PLAYING - AUDIO OUTPUT ERROR %d",__atomic_load_n(&v->audio_error,__ATOMIC_ACQUIRE));
    else snprintf(v->status,sizeof(v->status),"%s",
                  enable_audio_output?"PLAYING - VIDEO/AUDIO OUTPUT ACTIVE":"PLAYING - VIDEO OUTPUT ACTIVE");
    __atomic_store_n(&v->visible,1,__ATOMIC_RELEASE);
    return 0;
}
static int player_view_start_internal(player_view_t *v,const char *url,
                                        const char *virtual_path,
                                        int with_file_callbacks,int enable_audio_output,
                                        int start_when_ready) {
    SceAvPlayerInitData data; av_init_fn init_fn=NULL;
    av_add_source_fn add_fn=NULL; av_start_fn start_fn=NULL;
    av_stream_count_fn stream_count_fn=NULL;
    av_enable_stream_fn enable_stream_fn=NULL;
    av_get_stream_info_fn get_stream_info_fn=NULL;
    int rc;
    const char *add_source_uri=url;
    if(!v||!url)return -1;
    memset(v,0,sizeof(*v)); __atomic_store_n(&v->visible,0,__ATOMIC_RELAXED); v->audio_output_handle=-1;
    if(with_file_callbacks) {
        size_t url_len=strlen(url);
        if(!virtual_path || !virtual_path[0] ||
           url_len==0 || url_len>=sizeof(v->stream_url) ||
           strlen(virtual_path)>=sizeof(v->source_name)) return -1;
        memcpy(v->stream_url,url,url_len+1);
        snprintf(v->source_name,sizeof(v->source_name),"http://stream%s",virtual_path);
        add_source_uri=v->source_name;
    }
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
    rc=resolve_symbol(v->module_id,"sceAvPlayerStreamCount",(void **)&stream_count_fn); if(rc<0||!stream_count_fn)goto fail_symbol;
    rc=resolve_symbol(v->module_id,"sceAvPlayerEnableStream",(void **)&enable_stream_fn); if(rc<0||!enable_stream_fn)goto fail_symbol;
    /* Optional metadata probe; stream activation does not depend on this export. */
    (void)resolve_symbol(v->module_id,"sceAvPlayerGetStreamInfo",(void **)&get_stream_info_fn);
    v->start_fn=start_fn;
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
    data.debug_level=3;
    data.num_output_video_framebuffers=3;
    data.auto_start=0;
    /* sceAvPlayerInit returns the opaque handle itself; NULL is failure.
       It does not return an integer status code plus an output handle. */
    smarttube_boot_log("[AVPLAYER ABI] sizeof init=%u mem=%u file=%u event=%u",
        (unsigned)sizeof(SceAvPlayerInitData),(unsigned)sizeof(SceAvPlayerMemAllocator),
        (unsigned)sizeof(SceAvPlayerFileReplacement),(unsigned)sizeof(SceAvPlayerEventReplacement));
    smarttube_boot_log("[AVPLAYER ABI] init offsets mem=%u file=%u event=%u debug=%u priority=%u framebuffers=%u autoStart=%u reserved=%u defaultLanguage=%u",
        (unsigned)offsetof(SceAvPlayerInitData,memory_replacement),(unsigned)offsetof(SceAvPlayerInitData,file_replacement),
        (unsigned)offsetof(SceAvPlayerInitData,event_replacement),(unsigned)offsetof(SceAvPlayerInitData,debug_level),
        (unsigned)offsetof(SceAvPlayerInitData,base_priority),(unsigned)offsetof(SceAvPlayerInitData,num_output_video_framebuffers),
        (unsigned)offsetof(SceAvPlayerInitData,auto_start),(unsigned)offsetof(SceAvPlayerInitData,reserved),
        (unsigned)offsetof(SceAvPlayerInitData,default_language));
    smarttube_boot_log("[AVPLAYER ABI] mem fields object=%u allocate=%u deallocate=%u allocateTexture=%u deallocateTexture=%u",
        (unsigned)offsetof(SceAvPlayerMemAllocator,object),(unsigned)offsetof(SceAvPlayerMemAllocator,allocate),
        (unsigned)offsetof(SceAvPlayerMemAllocator,deallocate),(unsigned)offsetof(SceAvPlayerMemAllocator,allocate_texture),
        (unsigned)offsetof(SceAvPlayerMemAllocator,deallocate_texture));
    smarttube_boot_log("[AVPLAYER ABI] file fields object=%u open=%u close=%u readOffset=%u size=%u event fields object=%u callback=%u",
        (unsigned)offsetof(SceAvPlayerFileReplacement,object),(unsigned)offsetof(SceAvPlayerFileReplacement,open),
        (unsigned)offsetof(SceAvPlayerFileReplacement,close),(unsigned)offsetof(SceAvPlayerFileReplacement,read_offset),
        (unsigned)offsetof(SceAvPlayerFileReplacement,size),(unsigned)offsetof(SceAvPlayerEventReplacement,object),
        (unsigned)offsetof(SceAvPlayerEventReplacement,callback));
    smarttube_boot_log("[AVPLAYER] init begin callbacks=%d",with_file_callbacks);
    v->handle=init_fn(&data);
    smarttube_boot_log("[AVPLAYER] init result handle=%p",(void *)v->handle);
    if(v->handle==0) {
        v->last_error=-1;
        snprintf(v->status,sizeof(v->status),
                 "AVPLAYER INIT RETURNED NULL (ALLOCATOR / INIT FAILURE)");
        return -1;
    }
    {
        int memory_valid=data.memory_replacement.allocate==avplayer_allocate &&
            data.memory_replacement.deallocate==avplayer_deallocate &&
            data.memory_replacement.allocate_texture==avplayer_allocate_texture &&
            data.memory_replacement.deallocate_texture==avplayer_deallocate_texture;
        int callbacks_valid=!with_file_callbacks ||
            (data.file_replacement.object!=NULL &&
             data.file_replacement.open==avplayer_open_file &&
             data.file_replacement.close==avplayer_close_file &&
             data.file_replacement.read_offset==avplayer_read_offset_file &&
             data.file_replacement.size==avplayer_size_file);
        int event_valid=data.event_replacement.object==v &&
                        data.event_replacement.callback==avplayer_event_callback;
        smarttube_boot_log("[AVPLAYER] source setup uri=%s uri_bytes=%u source_type=ADD_SOURCE callbacks=%d memory_object=%p alloc=%p dealloc=%p alloc_texture=%p dealloc_texture=%p file_object=%p open=%p close=%p readOffset=%p size=%p event_object=%p event_callback=%p debug=%u framebuffers=%d auto_start=%d default_language=%p valid=%d",
            add_source_uri,(unsigned)strlen(add_source_uri),with_file_callbacks,
            data.memory_replacement.object,(void *)data.memory_replacement.allocate,
            (void *)data.memory_replacement.deallocate,(void *)data.memory_replacement.allocate_texture,
            (void *)data.memory_replacement.deallocate_texture,data.file_replacement.object,
            (void *)data.file_replacement.open,(void *)data.file_replacement.close,
            (void *)data.file_replacement.read_offset,(void *)data.file_replacement.size,
            data.event_replacement.object,(void *)data.event_replacement.callback,
            data.debug_level,data.num_output_video_framebuffers,data.auto_start,
            (const void *)data.default_language,memory_valid&&callbacks_valid&&event_valid);
        if(!memory_valid || !callbacks_valid || !event_valid) {
            v->last_error=-1;
            snprintf(v->status,sizeof(v->status),"AVPLAYER CALLBACK CONFIG INVALID");
            return -1;
        }
    }
    smarttube_boot_log("[AVPLAYER] AddSource begin uri=%s",add_source_uri);
    rc=add_fn(v->handle,add_source_uri);
    smarttube_boot_log("[AVPLAYER] AddSource rc=%d (0x%08X)",rc,(uint32_t)rc);
    v->add_source_error=rc;
    if(rc<0) {
        v->last_error=rc;
        snprintf(v->status,sizeof(v->status),"ADD SOURCE ERROR: %d (HANDLE RETAINED)",rc);
        return rc;
    }
    v->source_added=1;
    /* AddSource can return before READY is dispatched. Start only after the
       callback confirms the source is prepared. */
    {
        uint32_t waited=0;
        while(!__atomic_load_n(&v->event_ready,__ATOMIC_ACQUIRE) && waited<AVPLAYER_READY_TIMEOUT_US) {
            sceKernelUsleep(1000);
            waited+=1000;
        }
        if(!__atomic_load_n(&v->event_ready,__ATOMIC_ACQUIRE)) {
            v->last_error=-110; /* ETIMEDOUT */
            smarttube_boot_log("[AVPLAYER] READY timeout rc=%d last_event=0x%X event_count=%u read_calls=%u",
                v->last_error,(unsigned)__atomic_load_n(&v->event_last,__ATOMIC_RELAXED),
                __atomic_load_n(&v->event_count,__ATOMIC_RELAXED),
                __atomic_load_n(&v->file_read_calls,__ATOMIC_RELAXED));
            snprintf(v->status,sizeof(v->status),
                     "READY TIMEOUT - EVENT:%d COUNT:%u READ:%u",
                     __atomic_load_n(&v->event_last,__ATOMIC_RELAXED),
                     __atomic_load_n(&v->event_count,__ATOMIC_RELAXED),__atomic_load_n(&v->file_read_calls,__ATOMIC_RELAXED));
            return v->last_error;
        }
    }
    /* AvPlayer does not guarantee a default active stream. Start can return
       SCE_AVPLAYER_ERROR_OPERATION_FAILED (0x806A0002) when no stream has
       been enabled. Use the stream count and enable every source stream; this
       also works for the separate one-track YouTube video/audio MP4 sources.
       GetStreamInfo is deliberately not required because it returned
       0x806A0002 on this PS4 callback-backed source in the previous test. */
    {
        int32_t stream_count=stream_count_fn(v->handle);
        uint32_t stream_index;
        smarttube_boot_log("[AVPLAYER STREAM] StreamCount rc=%d",stream_count);
        if(stream_count<=0 || stream_count>32) {
            v->last_error=stream_count<0?stream_count:-1;
            snprintf(v->status,sizeof(v->status),"AVPLAYER STREAM COUNT ERROR: %d",stream_count);
            return v->last_error;
        }
        for(stream_index=0;stream_index<(uint32_t)stream_count;stream_index++) {
            SceAvPlayerStreamInfo stream_info;
            int32_t info_rc=-1;
            memset(&stream_info,0,sizeof(stream_info));
            /* Query only after READY, using the ABI-checked 40-byte structure. */
            if(get_stream_info_fn) info_rc=get_stream_info_fn(v->handle,stream_index,&stream_info);
            if(info_rc==0) {
                smarttube_boot_log("[AVPLAYER STREAM] GetStreamInfo index=%u rc=0 type=%u duration_ms=%llu start_ms=%llu info_size=%u",
                    stream_index,stream_info.type,(unsigned long long)stream_info.duration_ms,
                    (unsigned long long)stream_info.start_ms,(unsigned)sizeof(stream_info));
                if(stream_info.type!=(enable_audio_output?1u:0u))
                    smarttube_boot_log("[AVPLAYER STREAM] WARNING expected_type=%u actual_type=%u handle=%p",
                        enable_audio_output?1u:0u,stream_info.type,(void *)v->handle);
            } else {
                smarttube_boot_log("[AVPLAYER STREAM] GetStreamInfo index=%u rc=%d info_size=%u; attempting EnableStream",
                    stream_index,info_rc,(unsigned)sizeof(stream_info));
            }
            rc=enable_stream_fn(v->handle,stream_index);
            smarttube_boot_log("[AVPLAYER STREAM] EnableStream index=%u rc=%d",
                stream_index,rc);
            if(rc<0) {
                v->last_error=rc;
                snprintf(v->status,sizeof(v->status),"AVPLAYER ENABLE STREAM %u ERROR: %d",
                    stream_index,rc);
                return rc;
            }
        }
    }
    if(!start_when_ready) {
        snprintf(v->status,sizeof(v->status),"READY - WAITING FOR PAIRED START");
        return 0;
    }
    return player_view_activate(v,enable_audio_output);
fail_symbol:
    v->last_error=rc; snprintf(v->status,sizeof(v->status),"SYMBOL LOOKUP ERROR: %d",rc); return rc<0?rc:-1;
}
int player_view_start(player_view_t *v,const char *url) {
    return player_view_start_internal(v,url,"/stream/media.mp4",1,1,1);
}
int player_view_start_direct(player_view_t *v,const char *path) {
    return player_view_start_internal(v,path,NULL,0,1,1);
}
int player_view_start_adaptive(player_view_t *video,player_view_t *audio,
                               const char *video_url,const char *audio_url) {
    int rc;
    if(!video||!audio||video==audio||!video_url||!audio_url||
       !video_url[0]||!audio_url[0]) return -1;
    smarttube_boot_log("[AVPLAYER] adaptive pair begin video_bytes=%u audio_bytes=%u",
        (unsigned)strlen(video_url),(unsigned)strlen(audio_url));
    /* Prepare both streams independently and wait for READY on both before
       starting either decoder, minimizing the initial A/V clock offset. */
    rc=player_view_start_internal(video,video_url,"/stream/video.mp4",1,0,0);
    smarttube_boot_log("[AVPLAYER] adaptive video READY rc=%d ready=%d events=%u",
        rc,__atomic_load_n(&video->event_ready,__ATOMIC_ACQUIRE),
        __atomic_load_n(&video->event_count,__ATOMIC_RELAXED));
    if(rc<0) { player_view_stop(video); return rc; }
    rc=player_view_start_internal(audio,audio_url,"/stream/audio.mp4",1,1,0);
    smarttube_boot_log("[AVPLAYER] adaptive audio READY rc=%d ready=%d events=%u",
        rc,__atomic_load_n(&audio->event_ready,__ATOMIC_ACQUIRE),
        __atomic_load_n(&audio->event_count,__ATOMIC_RELAXED));
    if(rc<0) { player_view_stop(audio); player_view_stop(video); return rc; }
    if(!__atomic_load_n(&video->event_ready,__ATOMIC_ACQUIRE) ||
       !__atomic_load_n(&audio->event_ready,__ATOMIC_ACQUIRE)) {
        player_view_stop(audio); player_view_stop(video); return -110;
    }
    rc=player_view_activate(video,0);
    if(rc<0) { player_view_stop(audio); player_view_stop(video); return rc; }
    rc=player_view_activate(audio,1);
    if(rc<0) { player_view_stop(audio); player_view_stop(video); return rc; }
    rc=__atomic_load_n(&audio->audio_error,__ATOMIC_ACQUIRE);
    if(rc<0) {
        smarttube_boot_log("[AVPLAYER] adaptive audio output initialization failed rc=%d",rc);
        player_view_stop(audio); player_view_stop(video); return rc;
    }
    video->sync_peer=audio;
    audio->sync_peer=video;
    player_view_sync(video);
    smarttube_boot_log("[AVPLAYER] adaptive pair active video_handle=%p audio_handle=%p",
        (void *)video->handle,(void *)audio->handle);
    snprintf(video->status,sizeof(video->status),"PLAYING - DUAL AVPLAYER");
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
}
int player_view_toggle_pause(player_view_t *v) {
    int rc,peer_rc=0;
    if(!v||!v->active)return -1;
    rc=v->paused?v->resume_fn(v->handle):v->pause_fn(v->handle);
    if(v->sync_peer&&v->sync_peer->active) {
        player_view_t *p=v->sync_peer;
        peer_rc=v->paused?p->resume_fn(p->handle):p->pause_fn(p->handle);
        if(peer_rc==0)p->paused=!p->paused;
    }
    if(rc==0&&peer_rc==0) {
        v->paused=!v->paused;
        snprintf(v->status,sizeof(v->status),"%s",v->paused?"PAUSED":"PLAYING - DUAL AVPLAYER");
    } else {
        v->last_error=rc<0?rc:peer_rc;
        snprintf(v->status,sizeof(v->status),"PAUSE / RESUME ERROR: %d",v->last_error);
    }
    smarttube_boot_log("[AVPLAYER] pause_toggle rc=%d peer_rc=%d paused=%d",rc,peer_rc,v->paused);
    return rc<0?rc:peer_rc;
}
int player_view_seek(player_view_t *v,int64_t delta) {
    uint64_t now,target; int rc,peer_rc=0;
    if(!v||!v->active)return -1;
    now=player_view_current_time(v);
    if(delta<0) { uint64_t n=(uint64_t)(-delta); target=now>n?now-n:0; }
    else target=now+(uint64_t)delta;
    rc=v->jump_fn(v->handle,target);
    if(v->sync_peer&&v->sync_peer->active&&v->sync_peer->jump_fn)
        peer_rc=v->sync_peer->jump_fn(v->sync_peer->handle,target);
    smarttube_boot_log("[AVPLAYER] seek target_ms=%llu video_or_primary_rc=%d peer_rc=%d",
        (unsigned long long)target,rc,peer_rc);
    if(rc<0||peer_rc<0) {
        v->last_error=rc<0?rc:peer_rc;
        snprintf(v->status,sizeof(v->status),"SEEK ERROR: %d",v->last_error);
    }
    return rc<0?rc:peer_rc;
}
void player_view_sync(player_view_t *v) {
    player_view_t *peer;
    uint64_t primary_ms,peer_ms,diff,target;
    int rc;
    if(!v||!v->active||(peer=v->sync_peer)==NULL||!peer->active||
       !v->current_time_fn||!peer->current_time_fn||!peer->jump_fn)return;
    primary_ms=player_view_current_time(v);
    if(primary_ms>=v->sync_last_check_ms &&
       primary_ms-v->sync_last_check_ms<500u)return;
    v->sync_last_check_ms=primary_ms;
    peer_ms=player_view_current_time(peer);
    diff=primary_ms>peer_ms?primary_ms-peer_ms:peer_ms-primary_ms;
    /* Independent AvPlayer clocks can drift. Correct at most twice per second
       and only material drift to avoid repeatedly flushing decoder queues. */
    if(diff<120u)return;
    target=primary_ms;
    rc=peer->jump_fn(peer->handle,target);
    smarttube_boot_log("[AVPLAYER] sync primary_ms=%llu peer_ms=%llu drift_ms=%llu jump_rc=%d",
        (unsigned long long)primary_ms,(unsigned long long)peer_ms,
        (unsigned long long)diff,rc);
    if(rc<0) {
        v->last_error=rc;
        snprintf(v->status,sizeof(v->status),"A/V SYNC ERROR: %d",rc);
    }
}
uint64_t player_view_current_time(const player_view_t *v) { return v&&v->active&&v->current_time_fn?v->current_time_fn(v->handle):0; }
const char *player_view_status(const player_view_t *v) { return v&&v->status[0]?v->status:"PLAYER NOT STARTED"; }
void player_view_stop(player_view_t *v) {
    player_view_t *peer;
    if(!v)return;
    peer=v->sync_peer;
    v->sync_peer=NULL;
    if(peer&&peer->sync_peer==v)peer->sync_peer=NULL;
    if(peer&&peer->handle)player_view_stop(peer);
    avplayer_audio_stop(v);
    if(v->handle) { if(v->stop_fn)(void)v->stop_fn(v->handle); if(v->close_fn)(void)v->close_fn(v->handle); }
    if(v->local_file) { (void)fclose((FILE *)v->local_file); v->local_file=NULL; }
    (void)smarttube_avplayer_http_close(&v->http_file);
    v->handle=0; v->active=0; __atomic_store_n(&v->visible,0,__ATOMIC_RELEASE); v->paused=0;
    free(v->last_video_rgba);v->last_video_rgba=NULL;v->last_video_rgba_bytes=0;
}
