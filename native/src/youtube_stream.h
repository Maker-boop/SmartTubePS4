#ifndef SMARTTUBE_YOUTUBE_STREAM_H
#define SMARTTUBE_YOUTUBE_STREAM_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Resolve a public YouTube video to a direct progressive MP4 URL containing
   H.264 video and AAC audio. Cipher-only / adaptive-only responses fail closed. */
int32_t youtube_stream_resolve(const char *video_id,char *url,size_t url_cap,
                               char *reason,size_t reason_cap);
#ifdef __cplusplus
}
#endif
#endif
