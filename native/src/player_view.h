#ifndef SMARTTUBE_PLAYER_VIEW_H
#define SMARTTUBE_PLAYER_VIEW_H
#include <stdint.h>
#include <orbis/libkernel.h>
#include "av_player_abi.h"
#include "ps4_http_transport.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct player_view {
    struct player_view *sync_peer;
    uint64_t sync_last_check_ms;
    uint32_t module_id; SceAvPlayerHandle handle;
    smarttube_avplayer_http_file_t http_file;
    /* Per-player source context: signed HTTPS URL is never passed to AddSource. */
    char stream_url[16384];
    char source_name[32];
    void *local_file;
    uint32_t file_open_calls;
    uint32_t file_open_successes;
    int32_t file_open_error;
    int32_t file_open_last_return;
    uint32_t file_close_calls;
    int32_t file_close_last_return;
    uint32_t file_read_calls;
    int32_t file_read_last_return;
    uint64_t file_read_last_offset;
    uint32_t file_read_last_length;
    uint32_t file_size_calls;
    uint64_t file_size_last_return;
    int32_t add_source_error;
    int32_t start_error;
    int source_added, start_called, direct_path_mode;
    int active, visible, paused, last_error;
    volatile int event_ready;
    volatile int32_t event_last, event_source_last;
    volatile uint32_t event_count, event_error_count;
    volatile uintptr_t event_data_last;
    OrbisPthread audio_thread;
    volatile int audio_running;
    int audio_thread_started, audio_output_handle, audio_output_opened, audio_error;
    uint32_t audio_output_frames;
    uint32_t *last_video_rgba;
    size_t last_video_rgba_bytes;
    uint32_t last_video_width,last_video_height;
    int video_output_error;
    char status[128];
    int32_t (*start_fn)(SceAvPlayerHandle);
    int32_t (*pause_fn)(SceAvPlayerHandle);
    int32_t (*resume_fn)(SceAvPlayerHandle);
    int32_t (*jump_fn)(SceAvPlayerHandle,uint64_t);
    uint64_t (*current_time_fn)(SceAvPlayerHandle);
    int32_t (*stop_fn)(SceAvPlayerHandle);
    int32_t (*close_fn)(SceAvPlayerHandle);
    bool (*get_video_data_fn)(SceAvPlayerHandle,SceAvPlayerFrameInfo *);
    bool (*get_video_data_ex_fn)(SceAvPlayerHandle,SceAvPlayerFrameInfoEx *);
    bool (*get_audio_data_fn)(SceAvPlayerHandle,SceAvPlayerFrameInfo *);
    uint32_t video_probe_calls, video_probe_frames;
    uint32_t video_ex_probe_calls, video_ex_probe_frames;
    uint32_t audio_probe_calls, audio_probe_frames;
    uint32_t probe_width, probe_height, probe_pitch;
    uint64_t probe_video_timestamp, probe_video_plane_offset;
    uint8_t probe_luma_bit_depth, probe_chroma_bit_depth;
    uint32_t probe_audio_channels, probe_audio_sample_rate, probe_audio_size;
    uint8_t probe_video_bytes[16];
    uint32_t probe_video_bytes_count;
    int probe_video_is_ex;
} player_view_t;
int player_view_start(player_view_t *,const char *);
int player_view_start_direct(player_view_t *,const char *);
int player_view_start_adaptive(player_view_t *,player_view_t *,const char *,const char *);
int player_view_toggle_pause(player_view_t *);
int player_view_seek(player_view_t *,int64_t);
void player_view_sync(player_view_t *);
uint64_t player_view_current_time(const player_view_t *);
const char *player_view_status(const player_view_t *);
void player_view_stop(player_view_t *);
void player_view_poll_probe(player_view_t *);
int player_view_render_video(player_view_t *,uint32_t *rgba,int width,int height);
#ifdef __cplusplus
}
#endif
#endif
