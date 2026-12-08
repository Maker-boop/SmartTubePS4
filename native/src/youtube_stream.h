#ifndef SMARTTUBE_YOUTUBE_STREAM_H
#define SMARTTUBE_YOUTUBE_STREAM_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* quality: 0=auto, 1=1080p, 2=720p, 3=480p. */
/* Returns 0 for progressive/HLS, 2 for a separate adaptive video+audio pair. */
int32_t youtube_stream_resolve_ex(const char *video_id,int quality,
                                  char *url,size_t url_cap,
                                  char *audio_url,size_t audio_url_cap,
                                  char *reason,size_t reason_cap);
int32_t youtube_stream_resolve(const char *video_id,int quality,char *url,size_t url_cap,char *reason,size_t reason_cap);
#ifdef __cplusplus
}
#endif
#endif
