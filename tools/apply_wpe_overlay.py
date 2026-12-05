#!/usr/bin/env python3
"""Apply SmartTube's small, auditable UI overlay to the pinned OrbisWeb checkout."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
ORBI = ROOT / "vendor" / "orbisweb"
BROWSER = ORBI / "app" / "src" / "ui" / "browser.cpp"
PACKAGE = ORBI / "app" / "package.sh"
MARKER = "/* SMARTTUBE_WPE_OVERLAY_V1 */"

def replace_once(source: str, old: str, new: str, label: str) -> str:
    count = source.count(old)
    if count == 0 and MARKER in source:
        return source
    if count != 1:
        raise RuntimeError(f"{label}: expected exactly one anchor, found {count}")
    return source.replace(old, new, 1)

def main() -> int:
    if not BROWSER.is_file() or not PACKAGE.is_file():
        raise RuntimeError("vendor/orbisweb is missing; initialize the pinned submodule recursively")
    browser = BROWSER.read_text()
    package = PACKAGE.read_text()
    if MARKER in browser and "smarttube/index.html" in package:
        print("SmartTube WPE overlay already applied")
        return 0

    handler_anchor = "// orbisweb:// pages (v00.24's wisp:// too): about, and the icon it shows (the package's own, sce_sys/icon0.png)\n"
    handler = r'''/* SMARTTUBE_WPE_OVERLAY_V1 */
void serve_smarttube_page(WebKitURISchemeRequest *request, gpointer)
{
    const std::string uri = webkit_uri_scheme_request_get_uri(request);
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
    browser = replace_once(browser, handler_anchor, handler + handler_anchor, "insert URI handler")
    scheme_anchor = '    webkit_web_context_register_uri_scheme(S.context, "wisp", serve_wisp_page, nullptr, nullptr);\n'
    browser = replace_once(browser, scheme_anchor, scheme_anchor + '    webkit_web_context_register_uri_scheme(S.context, "smarttube", serve_smarttube_page, nullptr, nullptr);\n', "register URI scheme")
    home_anchor = '''    // (v1.01) the last run's tabs again (Settings > General > Open the last tabs again), else the home page
    const std::string restore = wisp_setting("restore_tabs", "crash");
    const bool want_restore = restore == "always" || (restore == "crash" && (last_run == "running" || last_run == "restart"));
    if (!want_restore || !restore_session())
        new_tab(wisp_setting("home", HOME_DEFAULT), nullptr, true);
'''
    browser = replace_once(browser, home_anchor, '    new_tab("smarttube://home", nullptr, true);\\n', "set SmartTube home")
    package_anchor = 'cp "$HERE/sce_sys/icon0.png" "$STAGE/sce_sys/"\n'
    package = replace_once(package, package_anchor, package_anchor + 'mkdir -p "$STAGE/wisp/smarttube"\ncp "$HERE/../../../wpe/ui/index.html" "$STAGE/wisp/smarttube/index.html"\n', "stage SmartTube page")
    BROWSER.write_text(browser)
    PACKAGE.write_text(package)
    print("Applied SmartTube WPE overlay: smarttube://home + packaged UI")
    return 0

if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"overlay error: {exc}", file=sys.stderr)
        raise SystemExit(1)
