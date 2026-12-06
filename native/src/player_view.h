#ifndef SMARTTUBE_PLAYER_VIEW_H
#define SMARTTUBE_PLAYER_VIEW_H
#include <stdint.h>
#include "av_player_abi.h"
#include "ps4_http_transport.h"
#ifdef __cplusplus
extern "C" {
#endif
#define PLAYER_EVENT_LOG_CAPACITY 8u
typedef struct player_event_record {
    volatile uint32_t sequence;
    volatile int32_t event_id;
    volatile int32_t source_id;
    volatile uintptr_t payload_address;
} player_event_record_t;

typedef struct player_view {
    uint32_t module_id; SceAvPlayerHandle handle;
    smarttube_avplayer_http_file_t http_file;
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
    char status[128];
    /* Callback-safe event telemetry. Payload is retained as an address only;
       event-specific payload layouts are not established by the public SDK. */
    volatile uint32_t event_log_sequence;
    volatile uint32_t event_count;
    volatile uint32_t ready_event_count;
    volatile int32_t last_event_id;
    volatile int32_t last_event_source_id;
    volatile uintptr_t last_event_payload_address;
    volatile uint32_t ready_wait_ms;
    volatile int ready_wait_timed_out;
    player_event_record_t event_log[PLAYER_EVENT_LOG_CAPACITY];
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
int player_view_start_if_ready(player_view_t *);
int player_view_toggle_pause(player_view_t *);
int player_view_seek(player_view_t *,int64_t);
uint64_t player_view_current_time(const player_view_t *);
const char *player_view_status(const player_view_t *);
void player_view_stop(player_view_t *);
void player_view_poll_probe(player_view_t *);
#ifdef __cplusplus
}
#endif
#endif
