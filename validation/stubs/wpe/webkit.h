#ifndef SMARTTUBE_WPEKIT_VALIDATION_STUB_H
#define SMARTTUBE_WPEKIT_VALIDATION_STUB_H

#include <gio/gio.h>

typedef GObject WebKitURISchemeRequest;
#define WEBKIT_URI_SCHEME_REQUEST(object) ((WebKitURISchemeRequest *)(object))

G_BEGIN_DECLS
const gchar *webkit_uri_scheme_request_get_uri(WebKitURISchemeRequest *request);
void webkit_uri_scheme_request_finish(WebKitURISchemeRequest *request,
                                      GInputStream *stream,
                                      gint64 stream_length,
                                      const gchar *content_type);
G_END_DECLS

#endif
