#ifndef PS4_HTTP_TRANSPORT_H
#define PS4_HTTP_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

#include "feed.h"

/* Feed transport adapter; feed callbacks initialize PS4 networking lazily. */
const feed_transport_t *smarttube_http_transport(void);
void smarttube_http_transport_shutdown(void);

/* Background-worker-only bounded GET; caller supplies a 512 KiB max buffer. */
int32_t smarttube_thumbnail_http_get(const char *url, uint8_t *out,
                                     size_t out_cap, size_t *out_size);

#endif
