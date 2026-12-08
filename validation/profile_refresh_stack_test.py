from pathlib import Path

root = Path(__file__).resolve().parents[1]
oauth = (root / "native/src/google_oauth.c").read_text()
profile = (root / "native/src/youtube_profile.c").read_text()
decoder = (root / "native/src/thumbnail_decode.c").read_text()
transport = (root / "native/src/ps4_http_transport.c").read_text()

# Large OAuth workspaces must be heap-backed, not nested on the profile thread stack.
assert "struct token_work" in oauth and "calloc(1,sizeof(*w))" in oauth
assert "struct save_work" in oauth and "calloc(1,sizeof(*w))" in oauth
assert "char token_json[8192]" in oauth
assert "form[FORM_CAP],resp[RESP_CAP]" in oauth
assert "refresh response has no refresh_token; loading saved token" in oauth
assert 'json_str(w->old,"refresh_token",w->r,sizeof(w->r))' in oauth
assert "refresh response access_token parse complete" in oauth

# Refresh POST transport must NUL-terminate within caller capacity; caller validates length too.
assert "out[total]='\\0';*out_size=total;rc=0;" in transport
assert "n>=sizeof(w->resp)" in oauth and "w->resp[n]=0;" in oauth

# Profile worker gets an explicit 512 KiB stack and uses the SDK attr API.
assert "scePthreadAttrInit(&attr)" in profile
assert "scePthreadAttrSetstacksize(&attr,512u*1024u)" in profile
assert "scePthreadCreate(&s_thread,&attr,profile_worker" in profile
assert "[PROFILE] channels JSON parse begin" in profile
assert "[PROFILE] avatar HTTP download rc=" in profile

# Decoder is CPU-side stb_image only; no VideoOut/GPU API may be called here.
assert "stbi_load_from_memory" in decoder
assert "sceVideoOut" not in decoder and "gpu" not in decoder.lower()
assert "[IMAGE] stb_image decode begin" in decoder
assert "[IMAGE] stb_image decode produced" in decoder

# Account persistence remains in place; this patch does not clear token/config/RTC paths.
assert 'TOK "/data/SmartTubePS4/token.json"' in oauth
assert 'CFG "/data/SmartTubePS4/oauth.json"' in oauth
print("OAuth refresh/profile stack regression checks passed.")
