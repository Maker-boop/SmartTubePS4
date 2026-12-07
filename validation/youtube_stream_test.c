#include "youtube_stream.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char *g_response;
int32_t smarttube_youtube_player_http_post(const char *body,char *out,
                                            size_t out_cap,size_t *out_size,
                                            int32_t *http_status) {
    size_t n;
    assert(body && strstr(body,"ANDROID_VR") && strstr(body,"dQw4w9WgXcQ"));
    assert(out && out_size && http_status);
    n=strlen(g_response);
    assert(n<out_cap);
    memcpy(out,g_response,n);
    *out_size=n;
    *http_status=200;
    return 0;
}
int main(void) {
    char url[4096],reason[112];
    int rc;
    g_response="{\"streamingData\":{\"formats\":["
      "{\"itag\":18,\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\","
      "\"url\":\"https://rr1---sn.googlevideo.com/videoplayback?expire=123&foo=low\","
      "\"bitrate\":500000},"
      "{\"itag\":22,\"mimeType\":\"video/mp4; codecs=avc1.64001F, mp4a.40.2\","
      "\"url\":\"https://rr2---sn.googlevideo.com/videoplayback?expire=456&foo=high\","
      "\"bitrate\":1000000}]}}";
    rc=youtube_stream_resolve("dQw4w9WgXcQ",url,sizeof(url),reason,sizeof(reason));
    assert(rc==0);
    assert(strstr(url,"rr2---sn.googlevideo.com")!=NULL);
    assert(strstr(reason,"H264/AAC")!=NULL);

    g_response="{\"streamingData\":{\"formats\":["
      "{\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\","
      "\"url\":\"https://googlevideo.com.evil.example/videoplayback\","
      "\"bitrate\":900000}]}}";
    rc=youtube_stream_resolve("dQw4w9WgXcQ",url,sizeof(url),reason,sizeof(reason));
    assert(rc<0);

    g_response="{\"streamingData\":{\"formats\":["
      "{\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\","
      "\"signatureCipher\":\"s=encrypted&url=https%3A%2F%2Frr1.googlevideo.com\"}]}}";
    rc=youtube_stream_resolve("dQw4w9WgXcQ",url,sizeof(url),reason,sizeof(reason));
    assert(rc<0);
    puts("YouTube H.264/AAC stream resolver tests passed");
    return 0;
}
