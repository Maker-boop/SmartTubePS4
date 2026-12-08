#ifndef PS4_HTTP_TRANSPORT_H
#define PS4_HTTP_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

#include "feed.h"
#include "update_package.h"

/* Feed transport adapter; feed callbacks initialize PS4 networking lazily. */
const feed_transport_t *smarttube_http_transport(void);
void smarttube_http_transport_shutdown(void);

/* Bounded HTTPS GET for the fixed official GitHub latest-release API endpoint.
   Returns HTTP status separately; body is caller-owned and never exceeds cap. */
int32_t smarttube_release_metadata_http_get(char *out, size_t out_cap,
                                             size_t *out_size, int32_t *http_status);

/* Downloads one allowlisted official release asset, follows up to three
   validated HTTPS redirects, and commits only after size/SHA-256 verification. */
int32_t smarttube_release_asset_http_download(const char *url,
                                               uint64_t expected_size,
                                               const char expected_sha256[65],
                                               const st_update_sink_t *sink,
                                               st_update_progress_fn progress_fn,
                                               void *progress_context,
                                               char *failure_stage,
                                               size_t failure_stage_cap);

/* Fetch and cache YouTube visitorData in memory; no token is persisted. */
int32_t smarttube_youtube_visitor_data(char *out,size_t out_cap);

/* Public InnerTube player endpoint; POST body/response are caller-owned. */
int32_t smarttube_youtube_player_http_post(const char *body,const char *client_name,
                                            const char *client_version,const char *user_agent,
                                            const char *visitor_id,
                                            char *out,size_t out_cap,size_t *out_size,
                                            int32_t *http_status);

/* Bounded HTTPS GET for allowlisted YouTube thumbnail hosts. */
int32_t smarttube_thumbnail_http_get(const char *url, uint8_t *out,
                                     size_t out_cap, size_t *out_size);

/* Random-access HTTP file adapter used by SceAvPlayer fileReplacement.
   The caller owns the URL buffer and keeps this state alive until close. */
typedef struct smarttube_avplayer_http_file {
    char url[16384];
    uint64_t size;
    int opened;
} smarttube_avplayer_http_file_t;
int32_t smarttube_avplayer_http_open(smarttube_avplayer_http_file_t *file,
                                     const char *url);
int32_t smarttube_avplayer_http_read(smarttube_avplayer_http_file_t *file,
                                     uint8_t *buffer, uint64_t offset,
                                     uint32_t length);
uint64_t smarttube_avplayer_http_size(const smarttube_avplayer_http_file_t *file);
int32_t smarttube_avplayer_http_close(smarttube_avplayer_http_file_t *file);

int32_t smarttube_oauth_http_post(const char *url,const char *body,char *out,size_t out_cap,size_t *out_size,int32_t *http_status);
/* Authenticated, bounded GET for the single read-only YouTube channel endpoint. */
int32_t smarttube_avatar_http_get(const char *url,uint8_t *out,size_t out_cap,size_t *out_size);
int32_t smarttube_youtube_api_http_get(const char *url,const char *bearer_token,
                                       char *out,size_t out_cap,size_t *out_size,
                                       int32_t *http_status);

#endif
