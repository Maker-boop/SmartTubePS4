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
assert "youtube_stream_resolve(" in main
assert "data.event_replacement.callback=avplayer_event_callback" in player
assert "SCE_AVPLAYER_STATE_READY" in player
assert "READY TIMEOUT" in player
assert "event_replacement" in player
assert "avc1" in resolver and "mp4a" in resolver
assert ".googlevideo.com" in resolver
assert "smarttube_youtube_player_http_post" in resolver
assert "Range" in transport and "sceHttpSetAutoRedirect(template_id,1)" in transport
assert "sceAudioOutOpen" in player and "sceAudioOutOutput" in player
assert "nv12_to_argb" in player and "player_view_render_video" in player
assert "youtube_stream.o" in makefile
assert ".mp4" not in manifest
assert "volatile uint32_t event_count" in header
print("Native YouTube playback source invariants passed.")
