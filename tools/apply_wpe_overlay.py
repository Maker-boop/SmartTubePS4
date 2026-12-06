#!/usr/bin/env python3
"""Apply the SmartTube home page and feed bridge to the pinned OrbisWeb checkout."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
ORBI = ROOT / "vendor" / "orbisweb"
BROWSER = ORBI / "app" / "src" / "ui" / "browser.cpp"
CMAKE = ORBI / "app" / "CMakeLists.txt"
PACKAGE = ORBI / "app" / "package.sh"
SETUP = ORBI / "scripts" / "setup-tree.sh"
MARKER = "/* SMARTTUBE_WPE_OVERLAY_V1 */"
REFERER_MARKER = "/* SMARTTUBE_YOUTUBE_REFERER_V1 */"
FEED_MARKER = "# SMARTTUBE_WPE_FEED_BRIDGE_V1"
TLS_MARKER = "# SMARTTUBE_WPE_TLS_BACKEND_V1"
SETUP_MARKER = "# SMARTTUBE_WPE_BUILD_PATH_V1"

def replace_once(source: str, old: str, new: str, label: str) -> str:
    count = source.count(old)
    if count != 1:
        raise RuntimeError(f"{label}: expected exactly one anchor, found {count}")
    return source.replace(old, new, 1)

def main() -> int:
    if not BROWSER.is_file() or not PACKAGE.is_file() or not CMAKE.is_file() or not SETUP.is_file():
        raise RuntimeError("vendor/orbisweb is missing; initialize the pinned submodule recursively")
    browser = BROWSER.read_text()
    cmake = CMAKE.read_text()
    package = PACKAGE.read_text()
    setup = SETUP.read_text()
    if FEED_MARKER in cmake and TLS_MARKER not in cmake:
        cmake = replace_once(cmake, FEED_MARKER,
            FEED_MARKER + "\n" + TLS_MARKER + "\ntarget_link_libraries(wisp PRIVATE ${WISP_SYSROOT}/lib/libgioopenssl.a)",
            "link OpenSSL GIO module into SmartTube UI process")
    if SETUP_MARKER not in setup:
        setup = replace_once(setup, 'PROJ="/mnt/e/PS4 Projects/Wisp"',
            SETUP_MARKER + '\nPROJ="${WISP_PROJECT_DIR:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"',
            "make OrbisWeb build path portable")

    if MARKER not in browser:
        browser = replace_once(browser, "#include <wpe/webkit.h>\n",
            '#include <wpe/webkit.h>\n#include <libsoup/soup.h>\n#include "feed_bridge.h"\n',
            "include feed bridge and libsoup headers")

        handler_anchor = "// orbisweb:// pages (v00.24's wisp:// too): about, and the icon it shows (the package's own, sce_sys/icon0.png)\n"
        handler = r'''/* SMARTTUBE_WPE_OVERLAY_V1 */
void serve_smarttube_page(WebKitURISchemeRequest *request, gpointer)
{
    const std::string uri = webkit_uri_scheme_request_get_uri(request);
    if (uri.find("smarttube://home/api/search?") == 0) {
        smarttube_feed_serve(request);
        return;
    }
    const size_t sep = uri.find("://");
    std::string page = sep == std::string::npos ? std::string() : uri.substr(sep + 3);
    const size_t query = page.find_first_of("?#");
    if (query != std::string::npos) page.resize(query);
    while (!page.empty() && page.back() == '/') page.pop_back();
    if (page.empty()) page = "home";
    if (page != "home") {
        GError *error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No such SmartTube page");
        webkit_uri_scheme_request_finish_error(request, error);
        g_error_free(error);
        return;
    }
    gchar *data = nullptr;
    gsize size = 0;
    const char *path = WISP_APP "/smarttube/index.html";
    if (!g_file_get_contents(path, &data, &size, nullptr)) {
        GError *error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "SmartTube home page is missing");
        webkit_uri_scheme_request_finish_error(request, error);
        g_error_free(error);
        return;
    }
    GBytes *bytes = g_bytes_new_take(data, size);
    GInputStream *stream = g_memory_input_stream_new_from_bytes(bytes);
    webkit_uri_scheme_request_finish(request, stream, static_cast<gint64>(size), "text/html");
    g_object_unref(stream);
    g_bytes_unref(bytes);
}

'''
        browser = replace_once(browser, handler_anchor, handler + handler_anchor, "insert SmartTube URI handler")

        scheme_anchor = '    webkit_web_context_register_uri_scheme(S.context, "wisp", serve_wisp_page, nullptr, nullptr);\n'
        browser = replace_once(browser, scheme_anchor, scheme_anchor + '    webkit_web_context_register_uri_scheme(S.context, "smarttube", serve_smarttube_page, nullptr, nullptr);\n', "register SmartTube URI scheme")

        home_anchor = '''    // (v1.01) the last run's tabs again (Settings > General > Open the last tabs again), else the home page
    const std::string restore = wisp_setting("restore_tabs", "crash");
    const bool want_restore = restore == "always" || (restore == "crash" && (last_run == "running" || last_run == "restart"));
    if (!want_restore || !restore_session())
        new_tab(wisp_setting("home", HOME_DEFAULT), nullptr, true);
'''
        browser = replace_once(browser, home_anchor, '    new_tab("smarttube://home", nullptr, true);\n', "set SmartTube home")

        adblock_anchor = '''    if (event == WEBKIT_LOAD_STARTED && webkit_web_view_get_uri(view))
        if (const int i = tab_index(view); i >= 0)
            ext::set_tab_adblock(S.tabs[i].id, !site_of(page_host(webkit_web_view_get_uri(view))).ads);
'''
        adblock_replacement = '''    if (event == WEBKIT_LOAD_STARTED && webkit_web_view_get_uri(view)) {
        if (const int i = tab_index(view); i >= 0) {
            const std::string host = page_host(webkit_web_view_get_uri(view));
            const bool smarttube_or_youtube = host == "home" || host == "youtube.com" ||
                host == "youtube-nocookie.com" || host.find(".youtube.com") != std::string::npos ||
                host.find(".youtube-nocookie.com") != std::string::npos;
            ext::set_tab_adblock(S.tabs[i].id, !(smarttube_or_youtube || site_of(host).ads));
        }
    }
'''
        browser = replace_once(browser, adblock_anchor, adblock_replacement, "allow official YouTube ads in SmartTube")
        browser = replace_once(browser,
            'if (ext::adblock() && wisp_setting_int("youtube_ad_skip", 1)) {',
            'if (false && ext::adblock() && wisp_setting_int("youtube_ad_skip", 1)) {',
            "disable YouTube ad-skipping script")

    if REFERER_MARKER not in browser:
        if "#include <libsoup/soup.h>" not in browser:
            browser = replace_once(browser, "#include <wpe/webkit.h>\\n",
                "#include <wpe/webkit.h>\\n#include <libsoup/soup.h>\\n",
                "include libsoup headers for YouTube Referer")
        referer_handler = r'''/* SMARTTUBE_YOUTUBE_REFERER_V1 */
// YouTube requires an HTTPS Referer identifying the installed application. STBP00001 is
// SmartTubePS4's PS4 TITLE_ID (sce_sys/param.sfo), not a fabricated web origin.
void smarttube_set_youtube_referer(WebKitWebView *, WebKitWebResource *, WebKitURIRequest *request, gpointer)
{
    if (!request)
        return;
    const char *uri = webkit_uri_request_get_uri(request);
    if (!uri)
        return;
    const bool youtube = g_str_has_prefix(uri, "https://www.youtube.com/") ||
        g_str_has_prefix(uri, "https://youtube.com/") ||
        g_str_has_prefix(uri, "https://m.youtube.com/") ||
        g_str_has_prefix(uri, "https://www.youtube-nocookie.com/") ||
        g_str_has_prefix(uri, "https://youtube-nocookie.com/");
    if (!youtube)
        return;
    SoupMessageHeaders *headers = webkit_uri_request_get_http_headers(request);
    if (headers)
        soup_message_headers_replace(headers, "Referer", "https://stbp00001/");
}

'''
        handler_anchor = "// orbisweb:// pages (v00.24's wisp:// too): about, and the icon it shows (the package's own, sce_sys/icon0.png)\n"
        browser = replace_once(browser, handler_anchor, referer_handler + handler_anchor,
            "add official YouTube app identity handler")
        signal_anchor = '    g_signal_connect(view, "decide-policy", G_CALLBACK(on_decide_policy), nullptr);\n'
        browser = replace_once(browser, signal_anchor,
            signal_anchor + '    g_signal_connect(view, "resource-load-started", G_CALLBACK(smarttube_set_youtube_referer), nullptr);\n',
            "attach YouTube Referer handler")

    cmake_anchor = "target_include_directories(wisp BEFORE PRIVATE"
    cmake_insert = '''# SMARTTUBE_WPE_FEED_BRIDGE_V1
# SMARTTUBE_WPE_TLS_BACKEND_V1
target_link_libraries(wisp PRIVATE ${WISP_SYSROOT}/lib/libgioopenssl.a)
target_sources(wisp PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../../native/src/innertube.c
    ${CMAKE_CURRENT_LIST_DIR}/../../../wpe/src/feed_bridge.cpp)
target_include_directories(wisp PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/../../../native/src
    ${CMAKE_CURRENT_LIST_DIR}/../../../wpe/include)
'''
    if FEED_MARKER not in cmake:
        cmake = replace_once(cmake, cmake_anchor, cmake_insert + cmake_anchor, "add feed bridge to WPE UI target")

    package_anchor = 'cp "$HERE/sce_sys/icon0.png" "$STAGE/sce_sys/"\n'
    if "wisp/smarttube/index.html" not in package:
        package = replace_once(package, package_anchor, package_anchor + 'mkdir -p "$STAGE/wisp/smarttube"\ncp "$HERE/../../../wpe/ui/index.html" "$STAGE/wisp/smarttube/index.html"\n', "stage SmartTube page")

    BROWSER.write_text(browser)
    CMAKE.write_text(cmake)
    PACKAGE.write_text(package)
    SETUP.write_text(setup)
    print("Applied SmartTube WPE UI, async feed bridge, TLS backend, and YouTube app Referer")
    return 0

if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"overlay error: {exc}", file=sys.stderr)
        raise SystemExit(1)
