from pathlib import Path

root = Path(__file__).resolve().parents[1]
main = (root / "native/src/main_ps4.c").read_text()
player = (root / "native/src/player_view.c").read_text()
header = (root / "native/src/player_view.h").read_text()
resolver = (root / "native/src/youtube_stream.c").read_text()
transport = (root / "native/src/ps4_http_transport.c").read_text()
makefile = (root / "Makefile").read_text()
manifest = (root / "pkg.gp4").read_text()

assert "/app0/assets/test.mp4" not in main
assert "youtube_stream_resolve(" in main and "youtube_stream_resolve_ex(" not in main
assert "player_view_start_adaptive(" in main
assert "g_native_audio_player" in main
assert "playback_start_worker" in main
assert "scePthreadCreate(&g_playback_thread,&attr" in main
assert "scePthreadAttrSetstacksize(&attr,512u*1024u)" in main
assert "g_playback_busy" in main
assert "playback_busy_load" in main and "playback_busy_store" in main
assert "__atomic_load_n(&g_playback_busy,__ATOMIC_ACQUIRE)" in main
assert "__atomic_store_n(&g_playback_busy,value,__ATOMIC_RELEASE)" in main
assert "player_status_setf" in main and "player_status_copy" in main
assert "vsnprintf(g_player_status,sizeof(g_player_status),format,args)" in main
assert "vplayer_status_setf" not in main
assert "__atomic_exchange_n(&g_player_status_lock,1,__ATOMIC_ACQUIRE)" in main
assert "__atomic_store_n(&g_player_status_lock,0,__ATOMIC_RELEASE)" in main
assert main.count("vsnprintf(g_player_status") == 1
assert "A READY or Start failure can leave one or both handles initialized." in main
assert "player_view_stop(&g_native_player);" in main
assert "g_playback_thread_started) { (void)scePthreadJoin(g_playback_thread,NULL)" in main
assert "memset(v,0,sizeof(*v)); __atomic_store_n(&v->visible,0,__ATOMIC_RELAXED);" in player
assert "__atomic_store_n(&v->visible,1,__ATOMIC_RELEASE)" in player
assert player.index("avplayer_audio_start(v);") < player.index("__atomic_store_n(&v->visible,1,__ATOMIC_RELEASE)")
assert "__atomic_load_n(&g_native_player.visible,__ATOMIC_ACQUIRE)" in main
assert "data.event_replacement.callback=avplayer_event_callback" in player
assert "player_view_start_adaptive" in player and "player_view_sync" in player
assert "youtube_stream_resolve_ex" not in resolver
assert "ADAPTIVE H264/AAC PAIR REQUIRES DUAL AVPLAYER" not in resolver
assert "char *audio_url,size_t audio_url_cap" in resolver
assert "int32_t youtube_stream_resolve(const char *video_id,int quality,char *url," in resolver
stream_test = (root / "validation/youtube_stream_test.c").read_text()
assert "rc==2" in stream_test and "a1.googlevideo.com" in stream_test
assert "Legacy single-URL callers" not in stream_test
assert "player_view_activate" in player
assert "sceAvPlayerStreamCount" in player and "sceAvPlayerEnableStream" in player
assert "sceAvPlayerGetStreamInfo" in player
assert "get_stream_info_fn(v->handle,stream_index,&stream_info)" in player
assert "info_size=%u" in player
assert "int32_t sceAvPlayerStart(SceAvPlayerHandle handle);" in (root / "native/src/av_player_abi.h").read_text()
assert "rc=v->start_fn(v->handle);" in player
assert "rc=v->start_fn(v->handle,enable_audio_output)" not in player
ready_block = player.split("/* AvPlayer does not guarantee a default active stream.",1)[1].split("if(!start_when_ready)",1)[0]
assert player.index("while(!__atomic_load_n(&v->event_ready") < player.index("get_stream_info_fn(v->handle,stream_index,&stream_info)")
assert "enable_stream_fn(v->handle,stream_index)" in ready_block
assert "Start succeeded; VideoOut frame polling armed" in player
assert "Start succeeded; AudioOut worker armed" in player
assert "sizeof(SceAvPlayerStreamInfo) == 40" in (root / "native/src/av_player_abi.h").read_text()
assert "offsetof(SceAvPlayerStreamInfo, duration_ms) == 24" in (root / "native/src/av_player_abi.h").read_text()
assert "stream_count_fn(v->handle)" in player
assert "enable_stream_fn(v->handle,stream_index)" in player
assert "AVPLAYER STREAM COUNT ERROR" in player
assert "AVPLAYER ENABLE STREAM" in player
assert player.index("enable_stream_fn(v->handle,stream_index)") < player.index("if(!start_when_ready)")
assert player.index("if(!start_when_ready)") < player.index("return player_view_activate(v,enable_audio_output)")
adaptive = player.split("int player_view_start_adaptive(",1)[1].split("void player_view_poll_probe(",1)[0]
assert adaptive.index('player_view_start_internal(video,video_url,"/stream/video.mp4",1,0,0)') < adaptive.index('player_view_start_internal(audio,audio_url,"/stream/audio.mp4",1,1,0)')
assert adaptive.index('player_view_start_internal(audio,audio_url,"/stream/audio.mp4",1,1,0)') < adaptive.index("player_view_activate(video,0)")
assert adaptive.index("player_view_activate(video,0)") < adaptive.index("player_view_activate(audio,1)")
assert "video->sync_peer=audio" in player and "audio->sync_peer=video" in player
assert "peer->jump_fn(peer->handle,target)" in player
assert "enable_audio_output" in player
assert "SCE_AVPLAYER_STATE_READY" in player
assert "READY TIMEOUT" in player
assert "event_replacement" in player
assert "avc1" in resolver and "mp4a" in resolver
assert ".googlevideo.com" in resolver
assert "smarttube_youtube_player_http_post" in resolver
assert "smarttube_oauth_access_token" not in resolver
assert "cl->user_agent,visitor_id[0]?visitor_id:NULL,response" in resolver
assert "visitorData" in resolver
assert "adaptiveFormats" in resolver and "hlsManifestUrl" in resolver
assert "adaptiveFormats[0] has_direct_url=0 keys=%s" in resolver
assert "hlsManifestUrl present=%d decoded=%d url_len=%u accepted=%d" in resolver
assert "adaptive candidate client=%s itag=%lu mimeType=%s has_direct_url=%d has_signatureCipher=%d url_len=%u rejection_reason=%s" in resolver
assert "SIGNATURE_CIPHER_UNSUPPORTED" in resolver
assert "URL_HOST_NOT_ALLOWED" in resolver
assert "URL_DECODE_FAILED_OR_TOO_LONG" in resolver
assert "ACCEPTED_H264_VIDEO" in resolver and "ACCEPTED_AAC_AUDIO" in resolver
assert "json_string_decode(url_value,url_end,c->url,sizeof(c->url))" in resolver
assert resolver.index('{"IOS","21.26.4"') < resolver.index('{"ANDROID_VR","1.61.48"')
assert resolver.index('{"ANDROID_VR","1.61.48"') < resolver.index('{"ANDROID","20.10.38"') < resolver.index('{"ANDROID_TESTSUITE","1.9"')
assert resolver.index('{"ANDROID_TESTSUITE","1.9"') < resolver.index('{"MWEB","2.20250101.00.00"')
assert resolver.index('{"MWEB","2.20250101.00.00"') < resolver.index('{"TVHTML5_SIMPLY_EMBEDDED_PLAYER","2.0"')
assert resolver.index('{"TVHTML5_SIMPLY_EMBEDDED_PLAYER","2.0"') < resolver.index('{"WEB_EMBEDDED_PLAYER","1.20250101.01.00"')
assert "deviceMake" in resolver and "Oculus" in resolver and "Quest 3" in resolver
assert "osName" in resolver and "Android" in resolver and "12L" in resolver
assert "thirdParty" in resolver and "https://youtube.com" in resolver
assert 'client=%s playabilityStatus.status=%s reason=%s' in resolver
assert 'error_status=%s' in resolver and 'error_code=%lu' in resolver and 'playabilityStatus.status=HTTP_ERROR' in resolver
assert '%.*s' not in resolver
assert 'adaptive pair begin video=%s audio=%s' not in player
assert 'adaptive pair begin video_bytes=%u audio_bytes=%u' in player
assert 'player_view_sync(v);' in player.split('int player_view_render_video(',1)[1].split('void player_view_poll_probe(',1)[0]
assert 'json_get_string(ps,pse,"reason",playability_reason' in resolver
assert "g_default_quality" in main and "480p" in main
assert "Range" in transport and "sceHttpSetAutoRedirect(template_id,1)" in transport
assert "sceAudioOutOpen" in player and "sceAudioOutOutput" in player
assert "nv12_to_argb" in player and "player_view_render_video" in player
assert "youtube_stream.o" in makefile
assert ".mp4" not in manifest
assert "volatile uint32_t event_count" in header
assert "__atomic_add_fetch(&v->event_count,1,__ATOMIC_RELAXED)" in player
assert "__atomic_store_n(&v->event_ready,1,__ATOMIC_RELEASE)" in player
assert "__atomic_load_n(&v->event_ready,__ATOMIC_ACQUIRE)" in player
assert "__atomic_load_n(&v->audio_running,__ATOMIC_ACQUIRE)" in player
assert "__atomic_store_n(&v->audio_running,0,__ATOMIC_RELEASE)" in player
assert "__atomic_store_n(&v->audio_error,rc,__ATOMIC_RELEASE)" in player
assert "__atomic_add_fetch(&v->file_read_calls,1,__ATOMIC_RELAXED)" in player
assert "__atomic_store_n(&v->file_read_last_offset,offset,__ATOMIC_RELAXED)" in player
assert "__atomic_load_n(&g_native_player.file_read_calls,__ATOMIC_RELAXED)" in main
assert "__atomic_load_n(&g_native_player.event_count,__ATOMIC_RELAXED)" in main
assert "__atomic_add_fetch(&v->audio_probe_calls,1,__ATOMIC_RELAXED)" in player
assert "__atomic_add_fetch(&v->audio_output_frames,AUDIO_GRAIN_FRAMES,__ATOMIC_RELAXED)" in player
assert "__atomic_load_n(&g_native_player.audio_probe_calls,__ATOMIC_RELAXED)" in main
assert "__atomic_load_n(&g_native_player.audio_output_frames,__ATOMIC_RELAXED)" in main
print("Native YouTube playback source invariants passed.")

assert 'sceHttpCreateTemplate(g_http_id,user_agent' in transport
assert 'X-YouTube-Client-Name' in transport
assert "X-Goog-Visitor-Id" in transport and "Authorization" in transport
player_post = transport.split("int32_t smarttube_youtube_player_http_post",1)[1].split("player_post_done:",1)[0]
assert "Authorization" not in player_post
assert "fetch_youtube_visitor_id" in transport and 'client_id="1"' in transport
assert "smarttube_youtube_visitor_data" in transport and "g_youtube_visitor_data_loaded" in transport
assert "https://youtubei.googleapis.com/youtubei/v1/visitor_id?prettyPrint=false" in transport
assert "responseContext" in transport and "visitorData endpoint status=%d transport_rc=%d response_bytes=%u extracted=%d" in transport
assert "https://youtubei.googleapis.com/youtubei/v1/player?prettyPrint=false" in transport
assert "response_bytes=%u" in resolver
assert 'client_id="3"' in transport and 'client_id="30"' in transport and 'client_id="2"' in transport
assert 'smarttube_boot_log("[STREAM] visitorData fetched and cached in memory length=%u"' in transport
assert 'sceHttpAddRequestHeader(request_id,"X-Goog-Visitor-Id",visitor_to_send,0)' in transport
assert "error_status=%s" in resolver and "error_code=%lu" in resolver
assert "%.*s" not in resolver
assert "adaptive pair begin video=%s audio=%s" not in player
assert "adaptive pair begin video_bytes=%u audio_bytes=%u" in player
assert "char stream_url[16384]" in header and "char source_name[64]" in header
assert '"http://stream%s"' in player
assert '"http://stream%s"' in player
assert "add_source_uri= v->source_name" not in player
assert "add_source_uri=v->source_name" in player
assert "rc=add_fn(v->handle,add_source_uri)" in player
assert "source setup uri=%s uri_bytes=%u source_type=ADD_SOURCE callbacks=%d" in player
assert "data.file_replacement.object!=NULL" in player
assert "data.file_replacement.open==avplayer_open_file" in player
assert "data.file_replacement.close==avplayer_close_file" in player
assert "data.file_replacement.read_offset==avplayer_read_offset_file" in player
assert "data.file_replacement.size==avplayer_size_file" in player
assert "strcmp(name,v->source_name)==0" in player
assert "smarttube_avplayer_http_open(&v->http_file,v->stream_url)" in player
assert "AVPLAYER ERROR: %d / 0x%08X" in main
assert "sizeof(SceAvPlayerInitData) == 120" in (root / "native/src/av_player_abi.h").read_text()
assert "offsetof(SceAvPlayerInitData, default_language) == 112" in (root / "native/src/av_player_abi.h").read_text()
assert "[AVPLAYER ABI] init offsets" in player
assert "[AVPLAYER CALLBACK] openFile ENTER" in player and "[AVPLAYER CALLBACK] openFile EXIT" in player
assert "[AVPLAYER CALLBACK] sizeFile ENTER" in player and "[AVPLAYER CALLBACK] sizeFile EXIT" in player
assert "[AVPLAYER CALLBACK] readOffsetFile ENTER" in player and "[AVPLAYER CALLBACK] readOffsetFile EXIT" in player
assert "[AVPLAYER CALLBACK] closeFile ENTER" in player and "[AVPLAYER CALLBACK] closeFile EXIT" in player
assert "nonnegative means open succeeded, with 0 a valid token; negative means error" in player
assert "typedef int32_t (*SceAvPlayerOpenFile)(void *object, const char *name);" in (root / "native/src/av_player_abi.h").read_text()
assert "sceHttpAbortRequest(request_id)" in transport
assert "AVPLAYER_HTTP_WORKER_STACK_SIZE (1024u * 1024u)" in transport
assert "scePthreadAttrSetstacksize(&attr,AVPLAYER_HTTP_WORKER_STACK_SIZE)" in transport
assert "avplayer_http_read_on_worker(file->url,range,buffer,length,&total_size)" in transport
assert "range worker ready stack=%u" in transport
assert "rc=avplayer_http_request(file->url,ORBIS_METHOD_GET,range,buffer,length,&total_size)" not in transport
assert "[AVPLAYER CALLBACK] eventCallback ENTER" in player and "[AVPLAYER CALLBACK] eventCallback EXIT" in player
assert "[STREAM] playback source selected result=%d mode=%s reason=%s" in main
assert "if(length==0) { rc=0; goto done; }" in player
assert "if(length>(uint32_t)INT32_MAX) goto done;" in player
assert "offset>(uint64_t)INT64_MAX" in player
assert "sceHttpAbortRequest(request_id)" in transport
assert "[AVPLAYER HTTP] size probe cleanup complete" in transport
assert "[AVPLAYER HTTP] read begin range=%s" in transport
assert "[AVPLAYER HTTP] read complete range=%s rc=%d" in transport
assert "if(rc>(int32_t)length) return -1;" in transport
assert "http://stream%s" in player
assert "[AVPLAYER HTTP] size probe GET Range bytes=0-0 begin" in transport

avplayer_http = transport.split("static int32_t avplayer_http_request", 1)[1].split("int32_t smarttube_avplayer_http_open", 1)[0]
assert "free(headers)" not in avplayer_http
assert "range response headers retained until request deletion" in avplayer_http
assert "size probe headers retained until request deletion" in avplayer_http
assert "player_view_sync(v);" in player.split("int player_view_render_video(",1)[1].split("void player_view_poll_probe(",1)[0]
profile = (root / "native/src/youtube_profile.c").read_text()
assert "s240-c-k-c0x00ffffff-no-rj" in profile
assert "image/jpeg, image/png" in transport
assert 'sceHttpAddRequestHeader(request_id,"User-Agent",user_agent,0)' in transport
assert 'player_view_start_direct(&g_native_player,stream_url)' in main
