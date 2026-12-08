#include "youtube_stream.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int smarttube_oauth_access_token(char *out,size_t cap){if(out&&cap)out[0]=0;return -1;}

int32_t smarttube_youtube_visitor_data(char *out,size_t cap)
{
    static const char value[]="visitor-test-123";
    if(!out||cap<=sizeof(value))return -1;
    memcpy(out,value,sizeof(value));
    return 0;
}

static const char *g_responses[4];
static int g_calls;
static char g_audio_url[16384];
int32_t smarttube_youtube_player_http_post(const char *body,const char *client_name,
                                            const char *client_version,const char *user_agent,const char *visitor_id,
                                            char *out,size_t out_cap,size_t *out_size,
                                            int32_t *http_status) {
    int idx;
    size_t n;
    assert(body && strstr(body,"dQw4w9WgXcQ"));
    if(strcmp(client_name,"IOS")==0)idx=0;
    else if(strcmp(client_name,"ANDROID_VR")==0)idx=1;
    else if(strcmp(client_name,"ANDROID")==0)idx=1;
    else if(strcmp(client_name,"ANDROID_TESTSUITE")==0)idx=1;
    else if(strcmp(client_name,"MWEB")==0)idx=1;
    else if(strcmp(client_name,"TVHTML5_SIMPLY_EMBEDDED_PLAYER")==0)idx=2;
    else {assert(strcmp(client_name,"WEB_EMBEDDED_PLAYER")==0);idx=3;}
    assert(client_version && user_agent && *user_agent);
    assert(visitor_id && strcmp(visitor_id,"visitor-test-123")==0);
    assert(strstr(body,client_name));
    assert(strstr(body,"\"visitorData\":\"visitor-test-123\""));
    if(strcmp(client_name,"ANDROID_VR")==0) {
        assert(strcmp(client_version,"1.61.48")==0);
        assert(strstr(user_agent,"com.google.android.youtube/1.61.48"));
        assert(strstr(user_agent,"Android 12L")&&strstr(user_agent,"Quest 3"));
        assert(strstr(body,"\"clientName\":\"ANDROID_VR\""));
        assert(strstr(body,"\"deviceMake\":\"Oculus\""));
        assert(strstr(body,"\"deviceModel\":\"Quest 3\""));
        assert(strstr(body,"\"osName\":\"Android\""));
        assert(strstr(body,"\"osVersion\":\"12L\""));
    }
    if(strcmp(client_name,"ANDROID")==0) {
        assert(strcmp(client_version,"20.10.38")==0);
        assert(strstr(user_agent,"com.google.android.youtube/20.10.38"));
        assert(strstr(body,"\\"clientName\\":\\"ANDROID\\""));
        assert(strstr(body,"\\"visitorData\\":\\"visitor-test-123\\""));
    }
    if(strcmp(client_name,"ANDROID_TESTSUITE")==0) {
        assert(strcmp(client_version,"1.9")==0);
        assert(strstr(user_agent,"com.google.android.youtube/1.9"));
        assert(strstr(body,"\"clientName\":\"ANDROID_TESTSUITE\""));
        assert(strstr(body,"\"visitorData\":\"visitor-test-123\""));
    }
    if(strcmp(client_name,"MWEB")==0) {
        assert(strcmp(client_version,"2.20250101.00.00")==0);
        assert(strstr(user_agent,"Mobile Safari"));
        assert(strstr(body,"\"clientName\":\"MWEB\""));
        assert(strstr(body,"\"visitorData\":\"visitor-test-123\""));
    }
    if(idx==2) {
        assert(strcmp(client_version,"2.0")==0);
        assert(strstr(user_agent,"SMART-TV")&&strstr(body,"\"clientScreen\":\"EMBED\""));
        assert(strstr(body,"\"thirdParty\":{\"embedUrl\":\"https://youtube.com\"}"));
    }
    if(idx==3) {
        assert(strcmp(client_version,"1.20250101.01.00")==0);
        assert(strstr(user_agent,"Chrome/")&&strstr(body,"\"clientName\":\"WEB_EMBEDDED_PLAYER\""));
    }
    if(idx==0) {
        assert(strcmp(client_version,"21.26.4")==0);
        assert(strstr(user_agent,"com.google.ios.youtube/21.26.4"));
        assert(strstr(body,"\"deviceMake\":\"Apple\""));
        assert(strstr(body,"\"deviceModel\":\"iPhone16,2\""));
        assert(strstr(body,"\"osName\":\"iPhone\""));
        assert(strstr(body,"\"osVersion\":\"18.3.2.22D82\""));
        assert(!strstr(body,"\"clientScreen\""));
    }
    if(g_calls==0)assert(idx==0); /* IOS must be queried first. */
    g_calls++;
    n=strlen(g_responses[idx] ? g_responses[idx] : "{}");
    assert(n<out_cap);
    memcpy(out,g_responses[idx] ? g_responses[idx] : "{}",n);
    *out_size=n;*http_status=200;return 0;
}
static void clear_responses(void){g_responses[0]=g_responses[1]=g_responses[2]=g_responses[3]="{}";g_calls=0;g_audio_url[0]=0;}
static int resolve_for_test(const char *video_id,int quality,char *url,size_t url_cap,char *reason,size_t reason_cap) {
    g_audio_url[0]=0;
    return youtube_stream_resolve(video_id,quality,url,url_cap,
                                  g_audio_url,sizeof(g_audio_url),reason,reason_cap);
}
int main(void) {
    char url[16384],reason[160];
    int rc;
    clear_responses();
    g_responses[0]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":["
      "{\"itag\":18,\"height\":360,\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\","
      "\"url\":\"https://rr1---sn.googlevideo.com/videoplayback?itag=18\",\"bitrate\":500000},"
      "{\"itag\":22,\"height\":720,\"mimeType\":\"video/mp4; codecs=avc1.64001F, mp4a.40.2\","
      "\"url\":\"https://rr2---sn.googlevideo.com/videoplayback?itag=22\",\"bitrate\":1000000},"
      "{\"itag\":37,\"height\":1080,\"mimeType\":\"video/mp4; codecs=avc1.640028, mp4a.40.2\","
      "\"url\":\"https://rr3---sn.googlevideo.com/videoplayback?itag=37\",\"bitrate\":2000000}]}}";
    rc=resolve_for_test("dQw4w9WgXcQ",2,url,sizeof(url),reason,sizeof(reason));
    assert(rc==0 && strstr(url,"itag=22") && strstr(reason,"H264/AAC") && g_calls==1);

    clear_responses();
    g_responses[0]="{\"streamingData\":{\"formats\":["
      "{\"itag\":18,\"height\":360,\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\",\"url\":\"https://r1.googlevideo.com/videoplayback\"},"
      "{\"itag\":22,\"height\":720,\"mimeType\":\"video/mp4; codecs=avc1.64001F, mp4a.40.2\",\"url\":\"https://r2.googlevideo.com/videoplayback\"},"
      "{\"itag\":18,\"height\":480,\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\",\"url\":\"https://r3.googlevideo.com/videoplayback?quality=480\"}]}}";
    rc=resolve_for_test("dQw4w9WgXcQ",3,url,sizeof(url),reason,sizeof(reason));
    assert(rc==0 && strstr(url,"quality=480"));

    clear_responses();
    g_responses[0]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[]}}";
    g_responses[1]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[]}}";
    g_responses[2]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":["
      "{\"itag\":18,\"height\":360,\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\","
      "\"url\":\"https://rr4---sn.googlevideo.com/videoplayback?itag=18\"}]}}";
    rc=resolve_for_test("dQw4w9WgXcQ",0,url,sizeof(url),reason,sizeof(reason));
    assert(rc==0 && strstr(url,"itag=18") && g_calls==6);

    clear_responses();
    g_responses[0]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":["
      "{\"itag\":22,\"height\":720,\"mimeType\":\"video/mp4; codecs=avc1.64001F, mp4a.40.2\","
      "\"url\":\"https://progressive.googlevideo.com/videoplayback\"}],"
      "\"hlsManifestUrl\":\"https://manifest.googlevideo.com/api/manifest/hls_variant/priority\"}}";
    rc=resolve_for_test("dQw4w9WgXcQ",2,url,sizeof(url),reason,sizeof(reason));
    assert(rc==0 && strstr(url,"hls_variant/priority") && strstr(reason,"HLS MANIFEST") && g_calls==1);

    clear_responses();
    g_responses[0]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[],\"adaptiveFormats\":["
      "{\"itag\":137,\"height\":1080,\"mimeType\":\"video/mp4; codecs=avc1.640028\",\"url\":\"https://v1.googlevideo.com/videoplayback\"},"
      "{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=mp4a.40.2\",\"url\":\"https://a1.googlevideo.com/videoplayback\",\"bitrate\":128000}],"
      "\"hlsManifestUrl\":\"https://manifest.googlevideo.com/api/manifest/hls_variant/test\"}}";
    rc=resolve_for_test("dQw4w9WgXcQ",3,url,sizeof(url),reason,sizeof(reason));
    assert(rc==0 && strstr(url,"manifest.googlevideo.com") && strstr(reason,"HLS") && g_calls==1);

    clear_responses();
    g_responses[0]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[],\"adaptiveFormats\":["
      "{\"itag\":137,\"height\":1080,\"mimeType\":\"video/mp4; codecs=avc1.640028\",\"url\":\"https://v1.googlevideo.com/videoplayback\"},"
      "{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=mp4a.40.2\",\"url\":\"https://a1.googlevideo.com/videoplayback\"}]}}";
    {
        char audio_url[16384];
        rc=youtube_stream_resolve("dQw4w9WgXcQ",0,url,sizeof(url),
                                   audio_url,sizeof(audio_url),reason,sizeof(reason));
        assert(rc==2);
        assert(strstr(url,"v1.googlevideo.com")!=NULL);
        assert(strstr(audio_url,"a1.googlevideo.com")!=NULL);
        assert(strstr(reason,"ADAPTIVE H264/AAC PAIR")!=NULL);
        assert(g_calls==1);
    }
    clear_responses();
    g_responses[0]="{\"streamingData\":{\"formats\":[{\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\","
      "\"url\":\"https://googlevideo.com.evil.example/videoplayback\"}]}}";
    rc=resolve_for_test("dQw4w9WgXcQ",0,url,sizeof(url),reason,sizeof(reason));
    assert(rc<0);

    clear_responses();
    g_responses[0]="{\"streamingData\":{\"formats\":[{\"mimeType\":\"video/mp4; codecs=avc1.42001E, mp4a.40.2\","
      "\"signatureCipher\":\"s=encrypted&url=https%3A%2F%2Frr1.googlevideo.com\"}]}}";
    rc=resolve_for_test("dQw4w9WgXcQ",0,url,sizeof(url),reason,sizeof(reason));
    assert(rc<0);
    /* Exercise the full adaptive-only IOS response shape, including nested
       range objects/audio metadata. Choose the best AVC video and AAC audio. */
    clear_responses();
    g_responses[0]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[],\"adaptiveFormats\":["
      "{\"itag\":136,\"height\":720,\"mimeType\":\"video/mp4; codecs=\\\"avc1.4d401f\\\"\",\"bitrate\":1200000,\"initRange\":{\"start\":\"0\",\"end\":\"699\"},\"indexRange\":{\"start\":\"700\",\"end\":\"899\"},\"audioTrack\":{\"displayName\":\"Original\",\"id\":\"en.0\"},\"url\":\"https://v720.googlevideo.com/videoplayback?itag=136\"},"
      "{\"itag\":137,\"height\":1080,\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"bitrate\":2400000,\"initRange\":{\"start\":\"0\",\"end\":\"699\"},\"url\":\"https://v1080.googlevideo.com/videoplayback?itag=137\"},"
      "{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\",\"bitrate\":128000,\"audioTrack\":{\"displayName\":\"English\",\"id\":\"en.0\"},\"url\":\"https://a128.googlevideo.com/videoplayback?itag=140\"},"
      "{\"itag\":141,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\",\"bitrate\":256000,\"url\":\"https://a256.googlevideo.com/videoplayback?itag=141\"}]}}";
    {
        char audio_url[4096];
        rc=youtube_stream_resolve("dQw4w9WgXcQ",0,url,sizeof(url),
                                   audio_url,sizeof(audio_url),reason,sizeof(reason));
        assert(rc==2);
        assert(strstr(url,"v1080.googlevideo.com")!=NULL);
        assert(strstr(audio_url,"a256.googlevideo.com")!=NULL);
        assert(strstr(reason,"ADAPTIVE H264/AAC PAIR")!=NULL);
        assert(g_calls==1);
    }
    /* Current YouTube signed URLs can exceed the old 4095-byte limit.
       Verify that both the resolver and its output buffers preserve them. */
    {
        static char long_response[12000];
        const char *prefix="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[],\"adaptiveFormats\":[{\"itag\":137,\"height\":1080,\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"url\":\"https://vlong.googlevideo.com/videoplayback?sig=";
        const char *suffix="\"},{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\",\"url\":\"https://along.googlevideo.com/videoplayback?itag=140\"}]}}";
        size_t pos=strlen(prefix);
        memcpy(long_response,prefix,pos);
        memset(long_response+pos,'x',5000);pos+=5000;
        memcpy(long_response+pos,suffix,strlen(suffix)+1);
        g_responses[0]=long_response;
        clear_responses();
        g_responses[0]=long_response;
        {
            char audio_url[16384];
            rc=youtube_stream_resolve("dQw4w9WgXcQ",0,url,sizeof(url),
                                       audio_url,sizeof(audio_url),reason,sizeof(reason));
            assert(rc==2);
            assert(strlen(url)>4096 && strstr(url,"vlong.googlevideo.com"));
            assert(strstr(audio_url,"along.googlevideo.com"));
        }
    }
    /* JSON Unicode escapes in signed URLs must decode before URL validation. */
    clear_responses();
    g_responses[0]="{\"playabilityStatus\":{\"status\":\"OK\"},\"streamingData\":{\"formats\":[],\"adaptiveFormats\":["
      "{\"itag\":137,\"height\":1080,\"mimeType\":\"video/mp4; codecs=\\\"avc1.640028\\\"\",\"url\":\"https://v1.googlevideo.com/videoplayback?itag=137\\u0026expire=123\"},"
      "{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\",\"url\":\"https://a1.googlevideo.com/videoplayback?itag=140\\u0026expire=123\"}]}}";
    {
        char audio_url[16384];
        rc=youtube_stream_resolve("dQw4w9WgXcQ",0,url,sizeof(url),
                                   audio_url,sizeof(audio_url),reason,sizeof(reason));
        assert(rc==2);
        assert(strstr(url,"&expire=123")!=NULL);
        assert(strstr(audio_url,"&expire=123")!=NULL);
    }
    puts("YouTube iOS-first multi-client HLS-first stream resolver tests passed");
    return 0;
}
