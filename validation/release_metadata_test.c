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
    const char *bad_tag = "{\\\"tag_name\\\":\\\"v2.1\\\",\\\"assets\\\":[]}";
    st_release_metadata_t m;
    assert(st_release_metadata_parse(good,strlen(good),&m));
    assert(strcmp(m.version,"2.10.0")==0);
    assert(strcmp(m.asset_name,"SmartTubePS4-v2.10.0.pkg")==0);
    assert(m.asset_size==123456);
    assert(!st_release_metadata_parse(bad_host,strlen(bad_host),&m));
    assert(!st_release_metadata_parse(bad_digest,strlen(bad_digest),&m));
    assert(!st_release_metadata_parse("{\"tag_name\":\"v2.1\",\"assets\":[]}",34,&m));
    puts("release metadata tests passed");
    return 0;
}
