#ifndef PS4_HTTP_TRANSPORT_H
#define PS4_HTTP_TRANSPORT_H

#include "feed.h"

/* Initialize the PS4 network/TLS/HTTP stack and expose the feed transport. */
const feed_transport_t *smarttube_http_transport(void);
void smarttube_http_transport_shutdown(void);

#endif
