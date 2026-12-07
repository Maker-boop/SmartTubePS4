#!/usr/bin/env python3
"""Regression checks for Google TV limited-input OAuth wiring."""
from pathlib import Path

main = Path("native/src/main_ps4.c").read_text(encoding="utf-8")
oauth = Path("native/src/google_oauth.c").read_text(encoding="utf-8")
header = Path("native/src/google_oauth.h").read_text(encoding="utf-8")
transport = Path("native/src/ps4_http_transport.c").read_text(encoding="utf-8")
makefile = Path("Makefile").read_text(encoding="utf-8")
workflow = Path(".github/workflows/build.yml").read_text(encoding="utf-8")

assert '#include "google_oauth.h"' in main
assert "smarttube_network_lock(void)" in main and "smarttube_network_unlock(void)" in main
assert "smarttube_oauth_snapshot(&oauth)" in main
assert "g_player_status[0] && g_search_index!=13" in main, "OAuth instructions must not be duplicated in the controller footer while the YouTube Account row is selected"
assert 'oauth.state==3?"SIGNED IN"' in main
assert "smarttube_oauth_start();" in main
assert "smarttube_oauth_shutdown();" in main
assert "/data/SmartTubePS4/oauth.json" in main
assert "/mnt/usb0/oauth.json" in main
assert "verification_url" in main and "user_code" in main
assert "verification_url_complete" in main
assert "verification_url_complete" in oauth
assert "state_set_complete_url(complete_url)" in oauth
assert "if(!complete_url[0])" in oauth
assert "verification_url_complete[0]?" in main
assert "qrcodegen_encodeText(payload" in main
assert "qrcodegen_Ecc_MEDIUM" in main
assert "draw_oauth_qr(fb,panel_x+790,390)" in main
assert "oauth.verification_url,3,rgb(132,238,180),panel_x+740" in main
assert "qrcodegen_getModule(g_oauth_qr,px,py)" in main
assert "quiet=4" in main
assert "qrcodegen.o" in makefile
assert "qrcodegen.h" in main
assert "static int g_oauth_page;" in main
assert "else if(g_search_index==13 && !g_oauth_page)" in main
assert "else if(g_oauth_page)" in main
oauth_page = main.split("} else if(g_oauth_page) {", 1)[1].split("} else if(g_video_count==0)", 1)[0]
assert "smarttube_oauth_snapshot(&oauth);" in oauth_page
assert "oauth_qr_prepare(&oauth);" in oauth_page
assert oauth_page.index("smarttube_oauth_snapshot(&oauth);") < oauth_page.index("oauth_qr_prepare(&oauth);")
assert '"Google TV sign-in"' in main
assert 'ENTER THIS CODE' in main
assert "text(fb,panel_x+48,554,oauth.user_code,7" in main
assert "g_oauth_page=1;" in main
assert "if(pressed&ORBIS_PAD_BUTTON_CIRCLE) g_oauth_page=0;" in main

assert '"/data/SmartTubePS4/oauth.json"' in oauth
assert '"/mnt/usb0/oauth.json"' in oauth
assert '"/data/SmartTubePS4/token.json"' in oauth
assert "OAUTH_CLIENT_ID" in oauth
assert "https://oauth2.googleapis.com/device/code" in oauth
assert "https://oauth2.googleapis.com/token" in oauth
assert "https://www.googleapis.com/auth/youtube.readonly" in oauth
for error in ("authorization_pending", "slow_down", "access_denied", "expired_token"):
    assert error in oauth
assert "chmod(TOK,0600)" in oauth
assert "refresh_token" in oauth and "device_code" in oauth
assert "smarttube_oauth_http_post" in oauth
assert "smarttube_oauth_shutdown" in oauth
assert "s_cancel" in oauth
assert "snprintf(id,ic,\"%s\",OAUTH_CLIENT_ID)" in oauth
assert "$(BUILD_DIR)/google_oauth.o" in makefile
assert "OAUTH_CLIENT_ID" in makefile
assert "chmod(CFG,0600)" in oauth
assert "feature/google-device-oauth-config" in workflow
assert "validation/google_oauth_source_test.py" in workflow
assert "smarttube_oauth_http_post" in transport
assert "https://oauth2.googleapis.com/device/code" in transport
assert "https://oauth2.googleapis.com/token" in transport
assert "SetAutoRedirect" in transport
assert "ssl_stage_init()" in transport and "http_stage_init()" in transport
assert "ST_OAUTH_CODE_CAP" in header
print("Google TV OAuth config import, device flow, token persistence, Settings UI, and build wiring checks passed.")
