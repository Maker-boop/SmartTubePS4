#ifndef SMARTTUBE_AV_PLAYER_ABI_H
#define SMARTTUBE_AV_PLAYER_ABI_H

/*
 * Reverse-engineered libSceAvPlayer ABI declarations.
 *
 * OpenOrbis v0.5.1 ships NID/link stubs with untyped declarations; these
 * layouts are cross-checked against the independent shadPS4 and fpPS4
 * implementations. They are not Sony-published SDK declarations. Keep
 * firmware 14.02 runtime behavior marked unverified until tested on-console.
 *
 * References:
 * - https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/v0.5.1/include/orbis/AvPlayer.h
 * - https://github.com/shadps4-emu/shadPS4/blob/main/src/core/libraries/avplayer/avplayer.h
 * - https://github.com/red-prig/fpPS4/blob/trunk/src/ps4_libsceavplayer.pas
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t SceAvPlayerHandle;

typedef void *(*SceAvPlayerAllocate)(void *object, uint32_t alignment, uint32_t size);
typedef void (*SceAvPlayerDeallocate)(void *object, void *memory);

typedef struct SceAvPlayerMemAllocator {
    void *object;
    SceAvPlayerAllocate allocate;
    SceAvPlayerDeallocate deallocate;
    SceAvPlayerAllocate allocate_texture;
    SceAvPlayerDeallocate deallocate_texture;
} SceAvPlayerMemAllocator;

typedef int32_t (*SceAvPlayerOpenFile)(void *object, const char *name);
typedef int32_t (*SceAvPlayerCloseFile)(void *object);
typedef int32_t (*SceAvPlayerReadOffsetFile)(void *object, uint8_t *buffer,
                                             uint64_t offset, uint32_t length);
typedef uint64_t (*SceAvPlayerGetFileSize)(void *object);

/* Orbis x86-64 callback ABI: int32_t is a 32-bit int; offsets and
   lengths retain their 64/32-bit widths. */
#if defined(__cplusplus)
static_assert(sizeof(SceAvPlayerOpenFile) == 8, "open callback pointer ABI");
static_assert(sizeof(SceAvPlayerCloseFile) == 8, "close callback pointer ABI");
static_assert(sizeof(SceAvPlayerReadOffsetFile) == 8, "read callback pointer ABI");
static_assert(sizeof(SceAvPlayerGetFileSize) == 8, "size callback pointer ABI");
#else
_Static_assert(sizeof(SceAvPlayerOpenFile) == 8, "open callback pointer ABI");
_Static_assert(sizeof(SceAvPlayerCloseFile) == 8, "close callback pointer ABI");
_Static_assert(sizeof(SceAvPlayerReadOffsetFile) == 8, "read callback pointer ABI");
_Static_assert(sizeof(SceAvPlayerGetFileSize) == 8, "size callback pointer ABI");
#endif

typedef struct SceAvPlayerFileReplacement {
    void *object;
    SceAvPlayerOpenFile open;
    SceAvPlayerCloseFile close;
    SceAvPlayerReadOffsetFile read_offset;
    SceAvPlayerGetFileSize size;
} SceAvPlayerFileReplacement;

typedef void (*SceAvPlayerEventCallback)(void *object, int32_t event,
                                         int32_t source_id, void *event_data);

typedef struct SceAvPlayerEventReplacement {
    void *object;
    SceAvPlayerEventCallback callback;
} SceAvPlayerEventReplacement;

typedef struct SceAvPlayerInitData {
    SceAvPlayerMemAllocator memory_replacement;
    SceAvPlayerFileReplacement file_replacement;
    SceAvPlayerEventReplacement event_replacement;
    uint32_t debug_level;
    uint32_t base_priority;
    int32_t num_output_video_framebuffers;
    bool auto_start;
    uint8_t reserved[3];
    const char *default_language;
} SceAvPlayerInitData;

typedef struct SceAvPlayerAudio {
    uint16_t channel_count;
    uint8_t reserved[2];
    uint32_t sample_rate;
    uint32_t size;
    char language_code[4];
} SceAvPlayerAudio;

typedef struct SceAvPlayerVideo {
    uint32_t width;
    uint32_t height;
    float aspect_ratio;
    char language_code[4];
} SceAvPlayerVideo;

typedef struct SceAvPlayerTimedText {
    char language_code[4];
    uint16_t text_size;
    uint16_t font_size;
    uint16_t top;
    uint16_t left;
    uint16_t bottom;
    uint16_t right;
} SceAvPlayerTimedText;

typedef union SceAvPlayerStreamDetails {
    uint8_t reserved[16];
    SceAvPlayerAudio audio;
    SceAvPlayerVideo video;
    SceAvPlayerTimedText timed_text;
} SceAvPlayerStreamDetails;

typedef struct SceAvPlayerFrameInfo {
    uint8_t *pData;
    uint32_t reserved;
    uint32_t reserved2;
    uint64_t timeStamp;
    SceAvPlayerStreamDetails details;
} SceAvPlayerFrameInfo;

typedef struct SceAvPlayerAudioEx {
    uint16_t channel_count;
    uint8_t reserved[2];
    uint32_t sample_rate;
    uint32_t size;
    uint8_t language_code[4];
    uint8_t reserved1[64];
} SceAvPlayerAudioEx;

typedef struct SceAvPlayerVideoEx {
    uint32_t width;
    uint32_t height;
    float aspect_ratio;
    char language_code[4];
    uint32_t frame_rate;
    uint32_t crop_left;
    uint32_t crop_right;
    uint32_t crop_top;
    uint32_t crop_bottom;
    uint32_t pitch;
    uint8_t luma_bit_depth;
    uint8_t chroma_bit_depth;
    uint8_t full_range;
    uint8_t reserved[37];
} SceAvPlayerVideoEx;

typedef struct SceAvPlayerTimedTextEx {
    char language_code[4];
    uint8_t reserved[76];
} SceAvPlayerTimedTextEx;

typedef union SceAvPlayerStreamDetailsEx {
    SceAvPlayerAudioEx audio;
    SceAvPlayerVideoEx video;
    SceAvPlayerTimedTextEx timed_text;
    uint8_t reserved[80];
} SceAvPlayerStreamDetailsEx;

typedef struct SceAvPlayerFrameInfoEx {
    uint8_t *pData;
    uint32_t reserved;
    uint32_t reserved2;
    uint64_t timeStamp;
    SceAvPlayerStreamDetailsEx details;
} SceAvPlayerFrameInfoEx;

typedef struct SceAvPlayerStreamInfo {
    uint32_t type;
    uint32_t reserved;
    SceAvPlayerStreamDetails details;
    uint64_t duration_ms;
    uint64_t start_ms;
} SceAvPlayerStreamInfo;

/* ABI layout checks for the x86-64 Orbis target. */
#if defined(__cplusplus)
static_assert(sizeof(SceAvPlayerMemAllocator) == 40, "memoryReplacement size");
static_assert(offsetof(SceAvPlayerMemAllocator, object) == 0, "memory object offset");
static_assert(offsetof(SceAvPlayerMemAllocator, allocate) == 8, "memory allocate offset");
static_assert(offsetof(SceAvPlayerMemAllocator, deallocate) == 16, "memory deallocate offset");
static_assert(offsetof(SceAvPlayerMemAllocator, allocate_texture) == 24, "memory allocateTexture offset");
static_assert(offsetof(SceAvPlayerMemAllocator, deallocate_texture) == 32, "memory deallocateTexture offset");
static_assert(sizeof(SceAvPlayerFileReplacement) == 40, "fileReplacement size");
static_assert(offsetof(SceAvPlayerFileReplacement, object) == 0, "file object offset");
static_assert(offsetof(SceAvPlayerFileReplacement, open) == 8, "file open offset");
static_assert(offsetof(SceAvPlayerFileReplacement, close) == 16, "file close offset");
static_assert(offsetof(SceAvPlayerFileReplacement, read_offset) == 24, "file readOffset offset");
static_assert(offsetof(SceAvPlayerFileReplacement, size) == 32, "file size offset");
static_assert(sizeof(SceAvPlayerEventReplacement) == 16, "eventReplacement size");
static_assert(offsetof(SceAvPlayerEventReplacement, object) == 0, "event object offset");
static_assert(offsetof(SceAvPlayerEventReplacement, callback) == 8, "event callback offset");
static_assert(offsetof(SceAvPlayerInitData, memory_replacement) == 0, "memoryReplacement offset");
static_assert(offsetof(SceAvPlayerInitData, file_replacement) == 40, "fileReplacement offset");
static_assert(offsetof(SceAvPlayerInitData, event_replacement) == 80, "eventReplacement offset");
static_assert(offsetof(SceAvPlayerInitData, debug_level) == 96, "debugLevel offset");
static_assert(offsetof(SceAvPlayerInitData, base_priority) == 100, "basePriority offset");
static_assert(offsetof(SceAvPlayerInitData, num_output_video_framebuffers) == 104, "numOutputVideoFrameBuffers offset");
static_assert(offsetof(SceAvPlayerInitData, auto_start) == 108, "autoStart offset");
static_assert(offsetof(SceAvPlayerInitData, default_language) == 112, "defaultLanguage offset");
static_assert(sizeof(SceAvPlayerInitData) == 120, "SceAvPlayerInitData ABI");
static_assert(sizeof(SceAvPlayerFrameInfo) == 40, "SceAvPlayerFrameInfo ABI");
static_assert(offsetof(SceAvPlayerFrameInfo, pData) == 0, "FrameInfo pData offset");
static_assert(offsetof(SceAvPlayerFrameInfo, timeStamp) == 16, "FrameInfo timeStamp offset");
static_assert(offsetof(SceAvPlayerFrameInfo, details) == 24, "FrameInfo details offset");
static_assert(sizeof(SceAvPlayerFrameInfoEx) == 104, "SceAvPlayerFrameInfoEx ABI");
static_assert(offsetof(SceAvPlayerFrameInfoEx, pData) == 0, "FrameInfoEx pData offset");
static_assert(offsetof(SceAvPlayerFrameInfoEx, timeStamp) == 16, "FrameInfoEx timeStamp offset");
static_assert(offsetof(SceAvPlayerFrameInfoEx, details) == 24, "FrameInfoEx details offset");
static_assert(sizeof(SceAvPlayerVideoEx) == 80, "SceAvPlayerVideoEx ABI");
static_assert(offsetof(SceAvPlayerVideoEx, pitch) == 36, "VideoEx pitch offset");
static_assert(sizeof(SceAvPlayerStreamInfo) == 40, "SceAvPlayerStreamInfo ABI"); 
static_assert(offsetof(SceAvPlayerStreamInfo, type) == 0, "StreamInfo type offset");
static_assert(offsetof(SceAvPlayerStreamInfo, reserved) == 4, "StreamInfo reserved offset");
static_assert(offsetof(SceAvPlayerStreamInfo, details) == 8, "StreamInfo details offset");
static_assert(offsetof(SceAvPlayerStreamInfo, duration_ms) == 24, "StreamInfo duration offset");
static_assert(offsetof(SceAvPlayerStreamInfo, start_ms) == 32, "StreamInfo start offset");
#else
_Static_assert(sizeof(SceAvPlayerMemAllocator) == 40, "memoryReplacement size");
_Static_assert(offsetof(SceAvPlayerMemAllocator, object) == 0, "memory object offset");
_Static_assert(offsetof(SceAvPlayerMemAllocator, allocate) == 8, "memory allocate offset");
_Static_assert(offsetof(SceAvPlayerMemAllocator, deallocate) == 16, "memory deallocate offset");
_Static_assert(offsetof(SceAvPlayerMemAllocator, allocate_texture) == 24, "memory allocateTexture offset");
_Static_assert(offsetof(SceAvPlayerMemAllocator, deallocate_texture) == 32, "memory deallocateTexture offset");
_Static_assert(sizeof(SceAvPlayerFileReplacement) == 40, "fileReplacement size");
_Static_assert(offsetof(SceAvPlayerFileReplacement, object) == 0, "file object offset");
_Static_assert(offsetof(SceAvPlayerFileReplacement, open) == 8, "file open offset");
_Static_assert(offsetof(SceAvPlayerFileReplacement, close) == 16, "file close offset");
_Static_assert(offsetof(SceAvPlayerFileReplacement, read_offset) == 24, "file readOffset offset");
_Static_assert(offsetof(SceAvPlayerFileReplacement, size) == 32, "file size offset");
_Static_assert(sizeof(SceAvPlayerEventReplacement) == 16, "eventReplacement size");
_Static_assert(offsetof(SceAvPlayerEventReplacement, object) == 0, "event object offset");
_Static_assert(offsetof(SceAvPlayerEventReplacement, callback) == 8, "event callback offset");
_Static_assert(offsetof(SceAvPlayerInitData, memory_replacement) == 0, "memoryReplacement offset");
_Static_assert(offsetof(SceAvPlayerInitData, file_replacement) == 40, "fileReplacement offset");
_Static_assert(offsetof(SceAvPlayerInitData, event_replacement) == 80, "eventReplacement offset");
_Static_assert(offsetof(SceAvPlayerInitData, debug_level) == 96, "debugLevel offset");
_Static_assert(offsetof(SceAvPlayerInitData, base_priority) == 100, "basePriority offset");
_Static_assert(offsetof(SceAvPlayerInitData, num_output_video_framebuffers) == 104, "numOutputVideoFrameBuffers offset");
_Static_assert(offsetof(SceAvPlayerInitData, auto_start) == 108, "autoStart offset");
_Static_assert(offsetof(SceAvPlayerInitData, default_language) == 112, "defaultLanguage offset");
_Static_assert(sizeof(SceAvPlayerInitData) == 120, "SceAvPlayerInitData ABI");
_Static_assert(sizeof(SceAvPlayerFrameInfo) == 40, "SceAvPlayerFrameInfo ABI");
_Static_assert(offsetof(SceAvPlayerFrameInfo, pData) == 0, "FrameInfo pData offset");
_Static_assert(offsetof(SceAvPlayerFrameInfo, timeStamp) == 16, "FrameInfo timeStamp offset");
_Static_assert(offsetof(SceAvPlayerFrameInfo, details) == 24, "FrameInfo details offset");
_Static_assert(sizeof(SceAvPlayerFrameInfoEx) == 104, "SceAvPlayerFrameInfoEx ABI");
_Static_assert(offsetof(SceAvPlayerFrameInfoEx, pData) == 0, "FrameInfoEx pData offset");
_Static_assert(offsetof(SceAvPlayerFrameInfoEx, timeStamp) == 16, "FrameInfoEx timeStamp offset");
_Static_assert(offsetof(SceAvPlayerFrameInfoEx, details) == 24, "FrameInfoEx details offset");
_Static_assert(sizeof(SceAvPlayerVideoEx) == 80, "SceAvPlayerVideoEx ABI");
_Static_assert(offsetof(SceAvPlayerVideoEx, pitch) == 36, "VideoEx pitch offset");
_Static_assert(sizeof(SceAvPlayerStreamInfo) == 40, "SceAvPlayerStreamInfo ABI"); 
_Static_assert(offsetof(SceAvPlayerStreamInfo, type) == 0, "StreamInfo type offset");
_Static_assert(offsetof(SceAvPlayerStreamInfo, reserved) == 4, "StreamInfo reserved offset");
_Static_assert(offsetof(SceAvPlayerStreamInfo, details) == 8, "StreamInfo details offset");
_Static_assert(offsetof(SceAvPlayerStreamInfo, duration_ms) == 24, "StreamInfo duration offset");
_Static_assert(offsetof(SceAvPlayerStreamInfo, start_ms) == 32, "StreamInfo start offset");
#endif

SceAvPlayerHandle sceAvPlayerInit(SceAvPlayerInitData *data);
int32_t sceAvPlayerAddSource(SceAvPlayerHandle handle, const char *path);
int32_t sceAvPlayerStart(SceAvPlayerHandle handle);
int32_t sceAvPlayerStreamCount(SceAvPlayerHandle handle);
int32_t sceAvPlayerGetStreamInfo(SceAvPlayerHandle handle, uint32_t id,
                                 SceAvPlayerStreamInfo *info);
int32_t sceAvPlayerEnableStream(SceAvPlayerHandle handle, uint32_t id);
int32_t sceAvPlayerPause(SceAvPlayerHandle handle);
int32_t sceAvPlayerResume(SceAvPlayerHandle handle);
int32_t sceAvPlayerJumpToTime(SceAvPlayerHandle handle, uint64_t time_ms);
uint64_t sceAvPlayerCurrentTime(SceAvPlayerHandle handle);
bool sceAvPlayerGetVideoData(SceAvPlayerHandle handle, SceAvPlayerFrameInfo *frame);
bool sceAvPlayerGetVideoDataEx(SceAvPlayerHandle handle, SceAvPlayerFrameInfoEx *frame);
bool sceAvPlayerGetAudioData(SceAvPlayerHandle handle, SceAvPlayerFrameInfo *frame);
int32_t sceAvPlayerStop(SceAvPlayerHandle handle);
int32_t sceAvPlayerClose(SceAvPlayerHandle handle);

#ifdef __cplusplus
}
#endif

#endif
