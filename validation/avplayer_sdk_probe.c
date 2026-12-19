#include "av_player_abi.h"

/* Retained references force the SDK linker stub to resolve every requested
 * entry point. This shared-object probe is built but never loaded or executed. */
__attribute__((used))
static SceAvPlayerHandle (*const ref_init)(SceAvPlayerInitData *) = sceAvPlayerInit;
__attribute__((used))
static int32_t (*const ref_add_source)(SceAvPlayerHandle, const char *) = sceAvPlayerAddSource;
__attribute__((used))
static int32_t (*const ref_start)(SceAvPlayerHandle) = sceAvPlayerStart;
__attribute__((used))
static int32_t (*const ref_stream_count)(SceAvPlayerHandle) = sceAvPlayerStreamCount;
__attribute__((used))
static int32_t (*const ref_stream_info)(SceAvPlayerHandle, uint32_t, SceAvPlayerStreamInfo *) = sceAvPlayerGetStreamInfo;
__attribute__((used))
static int32_t (*const ref_enable_stream)(SceAvPlayerHandle, uint32_t) = sceAvPlayerEnableStream;
__attribute__((used))
static int32_t (*const ref_pause)(SceAvPlayerHandle) = sceAvPlayerPause;
__attribute__((used))
static int32_t (*const ref_resume)(SceAvPlayerHandle) = sceAvPlayerResume;
__attribute__((used))
static int32_t (*const ref_jump)(SceAvPlayerHandle, uint64_t) = sceAvPlayerJumpToTime;
__attribute__((used))
static bool (*const ref_video)(SceAvPlayerHandle, SceAvPlayerFrameInfo *) = sceAvPlayerGetVideoData;
__attribute__((used))
static bool (*const ref_video_ex)(SceAvPlayerHandle, SceAvPlayerFrameInfoEx *) = sceAvPlayerGetVideoDataEx;
__attribute__((used))
static bool (*const ref_audio)(SceAvPlayerHandle, SceAvPlayerFrameInfo *) = sceAvPlayerGetAudioData;
__attribute__((used))
static int32_t (*const ref_stop)(SceAvPlayerHandle) = sceAvPlayerStop;
__attribute__((used))
static int32_t (*const ref_close)(SceAvPlayerHandle) = sceAvPlayerClose;

int avplayer_sdk_probe(void)
{
    return ref_init && ref_add_source && ref_start && ref_stream_count &&
           ref_stream_info && ref_enable_stream && ref_pause && ref_resume &&
           ref_jump && ref_video && ref_video_ex && ref_audio && ref_stop && ref_close;
}
