/*
 * innertube.h - portable InnerTube (ANDROID_VR) search client logic.
 *
 * No platform headers, no JSON library: this file is plain C99 so it compiles
 * and is tested on the host, then drops into native/src/main_ps4.c unchanged.
 * All public entry points use int32_t / plain char buffers, never SDK types.
 */
#ifndef INNERTUBE_H
#define INNERTUBE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Client identity the live ANDROID_VR endpoint requires. */
#define INNERTUBE_CLIENT_NAME    "ANDROID_VR"
#define INNERTUBE_CLIENT_VERSION "1.60.19"

/* Size caps the PS4 UI can live with; raise INNERTUBE_MAX_VIDEOS if needed. */
#define INNERTUBE_MAX_VIDEOS 64
#define INNERTUBE_ID_CAP     16  /* 11-char video id + NUL */
#define INNERTUBE_TITLE_CAP  192 /* UTF-8 bytes + NUL */
#define INNERTUBE_CHANNEL_CAP 96
#define INNERTUBE_STAT_CAP    48
#define INNERTUBE_DURATION_CAP 24
#define INNERTUBE_THUMBNAIL_CAP 256
#define INNERTUBE_STREAM_URL_CAP 4096
#define INNERTUBE_STREAM_MIME_CAP 160

typedef struct {
    char video_id[INNERTUBE_ID_CAP];
    char title[INNERTUBE_TITLE_CAP];
    char channel[INNERTUBE_CHANNEL_CAP];
    char view_count[INNERTUBE_STAT_CAP];
    char published_time[INNERTUBE_STAT_CAP];
    char duration[INNERTUBE_DURATION_CAP];
    char thumbnail_url[INNERTUBE_THUMBNAIL_CAP];
} innertube_video_t;

typedef struct {
    char url[INNERTUBE_STREAM_URL_CAP];
    char mime_type[INNERTUBE_STREAM_MIME_CAP];
    uint32_t height;
    uint32_t bitrate;
} innertube_stream_t;

typedef struct {
    innertube_video_t items[INNERTUBE_MAX_VIDEOS];
    int32_t count;     /* entries stored in items[] */
    int32_t found;     /* renderers seen, may exceed count if truncated */
} innertube_result_t;

/*
 * Writes the ANDROID_VR search request body for `query` into `out`.
 * Returns the body length in bytes (excluding NUL) on success, or a negative
 * value if the query is NULL or the body does not fit in out_cap.
 */
int32_t innertube_build_search_body(const char *query, char *out, size_t out_cap);

/*
 * Extracts compactVideoRenderer video IDs, titles, and available card metadata from a search response.
 * `len` may be strlen(json). Whitespace around ':' is tolerated. Returns the
 * number of renderers found (>= 0), or -1 if json/out is NULL.
 */
int32_t innertube_parse_search(const char *json, size_t len,
                               innertube_result_t *out);

/* Accept only HTTPS thumbnail URLs hosted by known YouTube image domains. */
int innertube_thumbnail_url_is_allowed(const char *url);

/* Build/parse the public InnerTube player request. The parser accepts only
   direct, muxed MP4 URLs with H.264 video + AAC audio; cipher-only formats,
   DASH pairs, DRM and non-googlevideo hosts are deliberately rejected. */
int32_t innertube_build_player_body(const char *video_id, char *out, size_t out_cap);
int32_t innertube_parse_player_response(const char *json, size_t len,
                                        innertube_stream_t *out);
int innertube_video_url_is_allowed(const char *url);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* INNERTUBE_H */
