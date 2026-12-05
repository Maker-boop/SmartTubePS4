/*
 * SmartTube WPE feed bridge.
 *
 * Runs the existing portable InnerTube request builder and parser in the
 * OrbisWeb UI process. libsoup performs the HTTPS request asynchronously;
 * WebKit's URI scheme response returns compact JSON to the same-origin page.
 */
#include "feed_bridge.h"

#include "innertube.h"

#include <libsoup/soup.h>
#include <gio/gio.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

/* This bridge runs in the UI process, not the TLS-enabled network child. */
extern "C" void g_io_openssl_load(GIOModule *module);

namespace {

constexpr const char *kEndpoint = "https://www.youtube.com/youtubei/v1/search";
constexpr const char *kUserAgent =
    "com.google.android.apps.youtube.vr.oculus/1.60.19 (Linux; U; Android 12; en_US)";
constexpr size_t kBodyLimit = 1024u * 1024u;
constexpr size_t kQueryLimit = 180u;

struct PendingSearch {
    WebKitURISchemeRequest *request = nullptr;
    SoupSession *session = nullptr;
    SoupMessage *message = nullptr;
};

void append_json_string(std::string &out, const char *value)
{
    static const char hex[] = "0123456789abcdef";
    out.push_back('"');
    if (value) {
        for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p) {
            switch (*p) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (*p < 0x20) {
                    out += "\\u00";
                    out.push_back(hex[*p >> 4]);
                    out.push_back(hex[*p & 0x0f]);
                } else {
                    out.push_back(static_cast<char>(*p));
                }
            }
        }
    }
    out.push_back('"');
}

void finish_json(WebKitURISchemeRequest *request, const std::string &json)
{
    GBytes *bytes = g_bytes_new(json.data(), json.size());
    GInputStream *stream = g_memory_input_stream_new_from_bytes(bytes);
    webkit_uri_scheme_request_finish(request, stream,
        static_cast<gint64>(json.size()), "application/json");
    g_object_unref(stream);
    g_bytes_unref(bytes);
}

void finish_error(WebKitURISchemeRequest *request, const char *message, int status)
{
    std::string json = "{\"error\":";
    append_json_string(json, message);
    json += ",\"status\":" + std::to_string(status) + "}";
    finish_json(request, json);
}

std::string decode_query(const char *uri)
{
    std::string raw;
    const char *q = std::strstr(uri, "?q=");
    if (!q) return raw;
    q += 3;
    while (*q && *q != '&' && *q != '#') raw.push_back(*q++);
    for (char &c : raw) {
        if (c == '+') c = ' ';
    }
    gchar *decoded = g_uri_unescape_string(raw.c_str(), nullptr);
    if (!decoded) return std::string();
    std::string result(decoded);
    g_free(decoded);
    if (result.size() > kQueryLimit) result.resize(kQueryLimit);
    return result;
}

void search_finished(GObject *source, GAsyncResult *result, gpointer user_data)
{
    PendingSearch *pending = static_cast<PendingSearch *>(user_data);
    GError *error = nullptr;
    GBytes *bytes = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
    if (!bytes) {
        finish_error(pending->request, error ? error->message : "YouTube request failed", 0);
        if (error) g_error_free(error);
    } else {
        const guint status = soup_message_get_status(pending->message);
        gsize length = 0;
        const char *data = static_cast<const char *>(g_bytes_get_data(bytes, &length));
        if (status != SOUP_STATUS_OK) {
            finish_error(pending->request, "YouTube search returned an HTTP error", static_cast<int>(status));
        } else if (!data || length == 0 || length > kBodyLimit) {
            finish_error(pending->request, "YouTube search response was empty or too large", static_cast<int>(status));
        } else {
            innertube_result_t parsed = {};
            const int32_t found = innertube_parse_search(data, length, &parsed);
            if (found < 0) {
                finish_error(pending->request, "Could not parse YouTube search response", static_cast<int>(status));
            } else {
                std::string json = "{\"count\":" + std::to_string(parsed.count) + ",\"found\":" +
                    std::to_string(parsed.found) + ",\"items\":[";
                for (int32_t i = 0; i < parsed.count; ++i) {
                    if (i) json.push_back(',');
                    json += "{\"id\":";
                    append_json_string(json, parsed.items[i].video_id);
                    json += ",\"title\":";
                    append_json_string(json, parsed.items[i].title);
                    json.push_back('}');
                }
                json += "]}";
                finish_json(pending->request, json);
            }
        }
        g_bytes_unref(bytes);
    }
    g_object_unref(pending->message);
    g_object_unref(pending->session);
    g_object_unref(pending->request);
    delete pending;
}

} // namespace

extern "C" void smarttube_feed_serve(WebKitURISchemeRequest *request)
{
    const char *uri = webkit_uri_scheme_request_get_uri(request);
    const std::string query = decode_query(uri ? uri : "");
    if (query.empty()) {
        finish_error(request, "Enter a search term", 400);
        return;
    }

    char body[512];
    const int32_t body_length = innertube_build_search_body(query.c_str(), body, sizeof(body));
    if (body_length <= 0) {
        finish_error(request, "Search term could not be encoded", 400);
        return;
    }

    static gsize tls_backend_loaded = 0;
    if (g_once_init_enter(&tls_backend_loaded)) {
        g_io_openssl_load(nullptr);
        g_once_init_leave(&tls_backend_loaded, 1);
    }

    SoupSession *session = soup_session_new();
    SoupMessage *message = soup_message_new("POST", kEndpoint);
    if (!session || !message) {
        if (session) g_object_unref(session);
        if (message) g_object_unref(message);
        finish_error(request, "Could not initialize HTTPS request", 500);
        return;
    }

    GBytes *request_body = g_bytes_new(body, static_cast<gsize>(body_length));
    soup_message_set_request_body_from_bytes(message, "application/json", request_body);
    g_bytes_unref(request_body);
    SoupMessageHeaders *headers = soup_message_get_request_headers(message);
    soup_message_headers_replace(headers, "Accept", "application/json");
    soup_message_headers_replace(headers, "User-Agent", kUserAgent);

    PendingSearch *pending = new PendingSearch;
    pending->request = WEBKIT_URI_SCHEME_REQUEST(g_object_ref(request));
    pending->session = session;
    pending->message = message;
    soup_session_send_and_read_async(session, message, G_PRIORITY_DEFAULT, nullptr,
        search_finished, pending);
}
