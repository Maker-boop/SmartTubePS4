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

void append_json_string(std::string &out, const char *value);
void finish_json(WebKitURISchemeRequest *request, const std::string &json);
void finish_error(WebKitURISchemeRequest *request, const char *message, int status);

struct PendingSearch {
    WebKitURISchemeRequest *request = nullptr;
    SoupSession *session = nullptr;
    SoupMessage *message = nullptr;
    GInputStream *response_stream = nullptr;
    std::vector<uint8_t> response_body;
};

void destroy_pending(PendingSearch *pending)
{
    if (pending->response_stream) g_object_unref(pending->response_stream);
    g_object_unref(pending->message);
    g_object_unref(pending->session);
    g_object_unref(pending->request);
    delete pending;
}

void fail_pending(PendingSearch *pending, const char *message, int status)
{
    finish_error(pending->request, message, status);
    destroy_pending(pending);
}

void complete_pending(PendingSearch *pending)
{
    const guint status = soup_message_get_status(pending->message);
    const char *data = reinterpret_cast<const char *>(pending->response_body.data());
    const gsize length = pending->response_body.size();
    if (!data || length == 0) {
        fail_pending(pending, "YouTube search response was empty", static_cast<int>(status));
        return;
    }

    innertube_result_t parsed = {};
    const int32_t found = innertube_parse_search(data, length, &parsed);
    if (found < 0) {
        fail_pending(pending, "Could not parse YouTube search response", static_cast<int>(status));
        return;
    }

    std::string json = "{\"count\":" + std::to_string(parsed.count) + ",\"found\":" +
        std::to_string(parsed.found) + ",\"items\":[";
    for (int32_t i = 0; i < parsed.count; ++i) {
        if (i) json.push_back(',');
        json += "{\"id\":";
        append_json_string(json, parsed.items[i].video_id);
        json += ",\"title\":";
        append_json_string(json, parsed.items[i].title);
        json += ",\"channel\":";
        append_json_string(json, parsed.items[i].channel);
        json += ",\"views\":";
        append_json_string(json, parsed.items[i].view_count);
        json += ",\"published\":";
        append_json_string(json, parsed.items[i].published_time);
        json += ",\"duration\":";
        append_json_string(json, parsed.items[i].duration);
        json.push_back('}');
    }
    json += "]}";
    finish_json(pending->request, json);
    destroy_pending(pending);
}

void response_chunk_read(GObject *source, GAsyncResult *result, gpointer user_data);

void read_next_response_chunk(PendingSearch *pending)
{
    constexpr gsize kReadChunk = 16u * 1024u;
    g_input_stream_read_bytes_async(pending->response_stream, kReadChunk,
        G_PRIORITY_DEFAULT, nullptr, response_chunk_read, pending);
}

void response_chunk_read(GObject *source, GAsyncResult *result, gpointer user_data)
{
    PendingSearch *pending = static_cast<PendingSearch *>(user_data);
    GError *error = nullptr;
    GBytes *chunk = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), result, &error);
    if (!chunk) {
        const char *message = error ? error->message : "Could not read YouTube response";
        std::string copy(message);
        if (error) g_error_free(error);
        fail_pending(pending, copy.c_str(), 0);
        return;
    }

    gsize length = 0;
    const guint8 *data = static_cast<const guint8 *>(g_bytes_get_data(chunk, &length));
    if (length == 0) {
        g_bytes_unref(chunk);
        complete_pending(pending);
        return;
    }

    if (length > kBodyLimit - pending->response_body.size()) {
        g_bytes_unref(chunk);
        fail_pending(pending, "YouTube search response exceeded the 1 MiB limit", 413);
        return;
    }

    pending->response_body.insert(pending->response_body.end(), data, data + length);
    g_bytes_unref(chunk);
    read_next_response_chunk(pending);
}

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
    GInputStream *stream = soup_session_send_finish(SOUP_SESSION(source), result, &error);
    if (!stream) {
        const char *message = error ? error->message : "YouTube request failed";
        std::string copy(message);
        if (error) g_error_free(error);
        fail_pending(pending, copy.c_str(), 0);
        return;
    }

    const guint status = soup_message_get_status(pending->message);
    if (status != SOUP_STATUS_OK) {
        g_object_unref(stream);
        fail_pending(pending, "YouTube search returned an HTTP error", static_cast<int>(status));
        return;
    }

    pending->response_stream = stream;
    pending->response_body.reserve(kBodyLimit);
    read_next_response_chunk(pending);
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

    /*
     * OrbisWeb's pinned scripts/build-deps.sh builds glib-networking 2.80.1
     * as a static OpenSSL GIO backend and explicitly uses this load entry
     * point with a NULL module in the app. Keep this paired with the
     * link-time archive symbol check in the WPE build workflow.
     */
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
    soup_session_send_async(session, message, G_PRIORITY_DEFAULT, nullptr,
        search_finished, pending);
}
