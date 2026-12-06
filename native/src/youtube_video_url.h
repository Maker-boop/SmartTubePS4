#ifndef SMARTTUBE_YOUTUBE_VIDEO_URL_H
#define SMARTTUBE_YOUTUBE_VIDEO_URL_H

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define SMARTTUBE_YOUTUBE_VIDEO_ID_LENGTH 11

static int smarttube_youtube_video_id_is_valid(const char *video_id)
{
    size_t i;
    if (!video_id || strlen(video_id) != SMARTTUBE_YOUTUBE_VIDEO_ID_LENGTH)
        return 0;
    for (i = 0; i < SMARTTUBE_YOUTUBE_VIDEO_ID_LENGTH; ++i) {
        unsigned char ch = (unsigned char)video_id[i];
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_' || ch == '-'))
            return 0;
    }
    return 1;
}

/* Returns 0 on success, -1 for an invalid ID, and -2 for a short output buffer. */
static int smarttube_youtube_embed_url(char *out, size_t out_size,
                                       const char *video_id)
{
    int written;
    if (!out || !smarttube_youtube_video_id_is_valid(video_id))
        return -1;
    written = snprintf(out, out_size,
                       "https://www.youtube.com/embed/%s?autoplay=1&fs=1&rel=0",
                       video_id);
    if (written < 0 || (size_t)written >= out_size)
        return -2;
    return 0;
}

#endif
