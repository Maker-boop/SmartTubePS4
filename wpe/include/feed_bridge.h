#ifndef SMARTTUBE_WPE_FEED_BRIDGE_H
#define SMARTTUBE_WPE_FEED_BRIDGE_H

#include <wpe/webkit.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Asynchronously serves smarttube://home/api/search?q=... as JSON. */
void smarttube_feed_serve(WebKitURISchemeRequest *request);

#ifdef __cplusplus
}
#endif

#endif
