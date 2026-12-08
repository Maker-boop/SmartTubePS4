#ifndef SMARTTUBE_YOUTUBE_STREAM_H
#define SMARTTUBE_YOUTUBE_STREAM_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* quality: 0=auto, 1=1080p, 2=720p, 3=480p. */
/* Stream URLs are bounded to 16 KiB to accommodate current signed YouTube URLs.
   Returns 0 for progressive/HLS, 2 for a separate adaptive video+audio pair.
   On return 2, url contains H.264 video and audio_url contains AAC audio. */
int32_t youtube_stream_resolve(const char *video_id,int quality,
                                  char *url,size_t url_cap,
                                  char *audio_url,size_t audio_url_cap,
                                  char *reason,size_t reason_cap);
#ifdef __cplusplus
}
#endif
#endif
