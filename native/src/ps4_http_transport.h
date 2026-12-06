#ifndef PS4_HTTP_TRANSPORT_H
#define PS4_HTTP_TRANSPORT_H

#include "feed.h"

/* Feed transport adapter; feed callbacks initialize PS4 networking lazily. */
const feed_transport_t *smarttube_http_transport(void);
void smarttube_http_transport_shutdown(void);

#endif
