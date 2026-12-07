from pathlib import Path

root = Path(__file__).resolve().parents[1]
profile = (root / "native/src/youtube_profile.c").read_text()
oauth = (root / "native/src/google_oauth.c").read_text()
player = (root / "native/src/player_view.c").read_text()
main = (root / "native/src/main_ps4.c").read_text()
boot = (root / "native/src/boot_log.h").read_text()

# A full-sized API response must still have a byte available for its NUL.
assert "malloc(YT_PROFILE_RESPONSE_CAP+1u)" in profile
assert "YT_PROFILE_RESPONSE_CAP+1u,&response_size,&status" in profile
assert "response_size>YT_PROFILE_RESPONSE_CAP" in profile

# Never free an avatar buffer that a render snapshot may still be reading.
assert "s_retired_avatar_pixels" in profile
assert "smarttube_thumbnail_free(s_retired_avatar_pixels[i])" in profile

# Diagnostic records are flushed to persistent storage immediately.
assert '"/data/SmartTubePS4/boot.log"' in boot
assert "fflush(file)" in boot
assert "[OAUTH] token poll begin" in oauth
assert "[OAUTH] refresh-token result" in oauth
assert "[PROFILE] avatar HTTP download" in profile
assert "[PROFILE] avatar image decode" in profile
assert "[THUMB] primary decode" in main
assert "[THUMB] texture generation" in main
assert "[UI] entering page index=" in main
assert "[AVPLAYER] video frame metadata" in player
assert "if(!frame.pData" in player

print("CE-34878 crash-hardening source checks passed.")
