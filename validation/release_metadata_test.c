#include "release_metadata.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>

int main(void) {
    const char *good =
      "{\"tag_name\":\"v2.10.0\",\"assets\":[{\"name\":\"SmartTubePS4-v2.10.0.pkg\","
      "\"browser_download_url\":\"https://github.com/Maker-boop/SmartTubePS4/releases/download/v2.10.0/SmartTubePS4-v2.10.0.pkg\","
      "\"digest\":\"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\","
      "\"size\":123456}]}";
    const char *bad_host =
      "{\"tag_name\":\"v2.10.0\",\"assets\":[{\"name\":\"SmartTubePS4-v2.10.0.pkg\","
      "\"browser_download_url\":\"https://evil.example/SmartTubePS4-v2.10.0.pkg\","
      "\"digest\":\"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"size\":123456}]}";
    const char *bad_digest =
      "{\"tag_name\":\"v2.10.0\",\"assets\":[{\"name\":\"SmartTubePS4-v2.10.0.pkg\","
      "\"browser_download_url\":\"https://github.com/Maker-boop/SmartTubePS4/releases/download/v2.10.0/SmartTubePS4-v2.10.0.pkg\","
      "\"digest\":\"sha256:bad\",\"size\":123456}]}";
    const char *too_large =
      "{\"tag_name\":\"v2.10.0\",\"assets\":[{\"name\":\"SmartTubePS4-v2.10.0.pkg\","
      "\"browser_download_url\":\"https://github.com/Maker-boop/SmartTubePS4/releases/download/v2.10.0/SmartTubePS4-v2.10.0.pkg\","
      "\"digest\":\"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\","
      "\"size\":536870913}]}";
    const char *bad_tag = "{\"tag_name\":\"v2.1\",\"assets\":[]}";
    const char *nested =
      "{\"tag_name\":\"v2.10.0\",\"draft\":false,\"assets\":[{\"uploader\":{\"login\":\"release-bot\"},"
      "\"labels\":[{\"name\":\"pkg\"}],\"name\":\"SmartTubePS4-v2.10.0.pkg\","
      "\"browser_download_url\":\"https://github.com/Maker-boop/SmartTubePS4/releases/download/v2.10.0/SmartTubePS4-v2.10.0.pkg\","
      "\"digest\":\"sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\",\"size\":123456}]}";
    st_release_metadata_t m;
    assert(st_release_metadata_parse(good,strlen(good),&m));
    assert(strcmp(m.version,"2.10.0")==0);
    assert(st_release_metadata_parse(nested,strlen(nested),&m));
    assert(strcmp(m.asset_name,"SmartTubePS4-v2.10.0.pkg")==0);
    assert(m.asset_size==123456);
    assert(st_release_version_compare("2.9.1","2.10.0")==-1);
    assert(st_release_version_compare("2.10.0","2.9.1")==1);
    assert(st_release_version_compare("2.10.0","2.10.0")==0);
    assert(st_release_version_compare("2.10","2.10.0")==-2);
    assert(st_release_version_compare("02.10.0","2.10.0")==-2);
    assert(st_release_version_compare("4294967296.0.0","1.0.0")==-2);
    assert(!st_release_metadata_parse(bad_host,strlen(bad_host),&m));
    assert(!st_release_metadata_parse(bad_digest,strlen(bad_digest),&m));
    assert(!st_release_metadata_parse(bad_tag,strlen(bad_tag),&m));
    assert(!st_release_metadata_parse(too_large,strlen(too_large),&m));

    assert(st_release_asset_url_allowed("https://github.com/Maker-boop/SmartTubePS4/releases/download/v2.10.0/file.pkg"));
    assert(st_release_asset_url_allowed("https://release-assets.githubusercontent.com/github-production-release-asset/123/file.pkg?token=abc"));
    assert(st_release_asset_url_allowed("https://objects.githubusercontent.com/github-production-release-asset/123/file.pkg?token=abc"));
    assert(st_release_asset_url_allowed("https://githubusercontent.com/downloads/file.pkg?token=abc"));
    assert(!st_release_asset_url_allowed("http://release-assets.githubusercontent.com/file.pkg"));
    assert(!st_release_asset_url_allowed("https://release-assets.githubusercontent.com.evil.example/file.pkg"));
    assert(!st_release_asset_url_allowed("https://release-assets.githubusercontent.com@evil.example/file.pkg"));
    assert(!st_release_asset_url_allowed("https://release-assets.githubusercontent.com:443/file.pkg"));
    assert(!st_release_asset_url_allowed("https://evil.example/file.pkg"));
    assert(!st_release_asset_url_allowed("https://release-assets.githubusercontent.com/file.pkg\r\nHost: evil"));

    {
        const char headers[] =
            "HTTP/1.1 302 Found\r\nLocation: https://release-assets.githubusercontent.com/file.pkg?sig=x\r\nContent-Length: 0\r\n\r\n";
        char location[1024];
        assert(st_release_redirect_location(headers,sizeof(headers)-1,location,sizeof(location)));
        assert(strcmp(location,"https://release-assets.githubusercontent.com/file.pkg?sig=x")==0);
        assert(st_release_redirect_location("HTTP/1.1 302 Found\\r\\nLocation: https://githubusercontent.com/downloads/file.pkg?token=x\\r\\n", sizeof("HTTP/1.1 302 Found\\r\\nLocation: https://githubusercontent.com/downloads/file.pkg?token=x\\r\\n")-1, location, sizeof(location)));
        {
            const char bad_headers[] =
                "HTTP/1.1 302 Found\r\nLocation: https://evil.example/file.pkg\r\n\r\n";
            assert(!st_release_redirect_location(bad_headers,sizeof(bad_headers)-1,
                                                 location,sizeof(location)));
        }
        assert(!st_release_redirect_location(
            "HTTP/1.1 302 Found\r\nLocation: https://github.com/file.pkg\r\nLocation: https://objects.githubusercontent.com/file.pkg\r\n",
            sizeof("HTTP/1.1 302 Found\r\nLocation: https://github.com/file.pkg\r\nLocation: https://objects.githubusercontent.com/file.pkg\r\n")-1,
            location,sizeof(location)));
    }
    puts("release metadata tests passed");
    return 0;
}
