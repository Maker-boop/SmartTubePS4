#include "innertube.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const char valid_response[] =
"{\"playabilityStatus\":{\"status\":\"OK\"},"
"\"streamingData\":{\"formats\":["
"{\"itag\":18,\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001E, mp4a.40.2\\\"\","
"\"url\":\"https://rr1---sn-abc.googlevideo.com/videoplayback?expire=999999&itag=18\","
"\"height\":360,\"bitrate\":500000},"
"{\"itag\":22,\"mimeType\":\"video/mp4; codecs=\\\"avc1.64001F, mp4a.40.2\\\"\","
"\"url\":\"https://rr1---sn-abc.googlevideo.com/videoplayback?expire=999999&itag=22\","
"\"height\":720,\"bitrate\":1800000}]}}";

int main(void) {
    char body[512];
    innertube_stream_t stream;
    int32_t n=innertube_build_player_body("dQw4w9WgXcQ",body,sizeof(body));
    assert(n>0);
    assert(strstr(body,"\"videoId\":\"dQw4w9WgXcQ\"")!=NULL);
    assert(innertube_build_player_body("not-a-video-id",body,sizeof(body))<0);
    assert(innertube_parse_player_response(valid_response,sizeof(valid_response)-1,&stream)==1);
    assert(stream.height==720);
    assert(strstr(stream.mime_type,"avc1")!=NULL);
    assert(strstr(stream.mime_type,"mp4a")!=NULL);
    assert(strstr(stream.url,"itag=22")!=NULL);
    assert(innertube_video_url_is_allowed(stream.url));
    {
        const char cipher_only[]=
        "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":["
        "{\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001E, mp4a.40.2\\\"\","
        "\"signatureCipher\":\"url%3Dhttps%253A%252F%252Frr1---sn.googlevideo.com%252Fvideoplayback\"}]}}";
        assert(innertube_parse_player_response(cipher_only,sizeof(cipher_only)-1,&stream)==-3);
    }
    {
        const char bad_host[]=
        "{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":["
        "{\"mimeType\":\"video/mp4; codecs=\\\"avc1.42001E, mp4a.40.2\\\"\","
        "\"url\":\"https://rr1.googlevideo.com.evil.example/videoplayback\","
        "\"height\":360,\"bitrate\":500000}]}}";
        assert(innertube_parse_player_response(bad_host,sizeof(bad_host)-1,&stream)==-3);
    }
    {
        const char gated[]="{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\"}}";
        assert(innertube_parse_player_response(gated,sizeof(gated)-1,&stream)==-2);
    }
    puts("InnerTube player resolver tests passed");
    return 0;
}
