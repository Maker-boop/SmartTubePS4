#!/usr/bin/env python3
"""Static geometry and controller regression checks for the PS4 TV layout."""
from pathlib import Path
import re
import xml.etree.ElementTree as ET

source = Path("native/src/main_ps4.c").read_text(encoding="utf-8")
transport = Path("native/src/ps4_http_transport.c").read_text(encoding="utf-8")

def macro(name):
    match = re.search(r"^#define " + re.escape(name) + r" (.+)$", source, re.M)
    assert match, f"missing layout constant: {name}"
    return int(match.group(1), 0)

assert macro("SCREEN_W") == 1920
assert macro("SCREEN_H") == 1080
assert macro("TV_SAFE_HORIZONTAL") == 64
assert macro("TV_SAFE_VERTICAL") == 44
assert macro("TV_SIDEBAR_WIDTH") == 380
assert macro("TV_CARD_WIDTH") == 430
assert macro("TV_CARD_HEIGHT") == 242
assert macro("TV_CARD_GAP") == 32

# Evaluate the intended three-column geometry independently of the C preprocessor.
sidebar = macro("TV_SIDEBAR_WIDTH")
safe_x = macro("TV_SAFE_HORIZONTAL")
card_w = macro("TV_CARD_WIDTH")
gap = macro("TV_CARD_GAP")
x0 = sidebar + safe_x
x1 = x0 + card_w + gap
x2 = x1 + card_w + gap
assert (x0, x1, x2) == (444, 906, 1368)
assert x2 + card_w <= macro("SCREEN_W") - safe_x

row_start = macro("TV_SIDEBAR_ROW_START")
row_step = macro("TV_SIDEBAR_ROW_STEP")
row_height = macro("TV_SIDEBAR_ROW_HEIGHT")
assert row_start + 13 * row_step + row_height <= macro("SCREEN_H") - macro("TV_SAFE_VERTICAL")
footer = macro("TV_FOOTER_Y")
assert footer + 54 <= macro("SCREEN_H") - macro("TV_SAFE_VERTICAL")
# Derive the second shelf's actual y-coordinate instead of relying on a stale constant.
shelf_match = re.search(r"const int shelf_y\[2\]=\{(\d+),(\d+)\};", source)
assert shelf_match, "missing two-row shelf geometry"
shelf_y = [int(shelf_match.group(1)), int(shelf_match.group(2))]
assert shelf_y[1] - shelf_y[0] >= macro("TV_CARD_HEIGHT") + 150, "shelves are too close for two-line titles and metadata"
shelf_bottom_meta = shelf_y[1] + macro("TV_CARD_HEIGHT") + 76 + 18
assert shelf_bottom_meta <= footer, "bottom card metadata collides with the footer"

# The GP4 manifest must be valid XML; literal backslash-n escapes break packaging.
manifest = ET.parse("pkg.gp4").getroot()
asset_paths = {node.attrib.get("targ_path") for node in manifest.findall("./files/file")}
assert "assets/Roboto.ttf" in asset_paths
assert "assets/Roboto-OFL.txt" in asset_paths
assert "assets/test.mp4" not in asset_paths
assert "test.mp4" not in Path("Makefile").read_text(encoding="utf-8")
assert "test.mp4" not in Path(".github/workflows/build.yml").read_text(encoding="utf-8")
assert "content_len_type == ST_HTTP_CONTENTLEN_EXIST" in transport
assert "ST_HTTP_CONTENTLEN_NOT_FOUND" in transport
assert "ST_HTTP_CONTENTLEN_CHUNK_ENC" in transport
assert "st_update_download_verified(release_http_stream_read" in transport

# The navigation must move in three-column rows, not the former four-column grid.
assert "g_selected>=3) g_selected-=3" in source
assert "g_selected+3<g_video_count) g_selected+=3" in source
assert "g_selected%3==0" in source
assert "g_selected%3<2" in source

# Search is reachable with Triangle even from the player sub-view.
assert "else if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) player_view_stop(&g_native_player);" in source
assert "if(pressed&ORBIS_PAD_BUTTON_TRIANGLE) {\n            if(g_search_overlay)g_search_overlay=0;else open_search_dialog();" in source


# Long titles must wrap within a 430px card at the 21px Roboto size.
assert "g_videos[idx].title_lines[0]" in source and "g_videos[idx].title_lines[1]" in source
assert "g_search_index>=8&&g_search_index<=12" in source
assert "draw_card_metadata" in source and "draw_circle(fb,cursor+5,y+7,2,c)" in source
assert "pixel(fb,cx-4,cy+16,face)" in source, "empty-state cloud should have a sad face"
assert "draw_nav_icon(fb,icon_x,yy+13,col,fg)" in source
print("PS4 1080p safe-area, three-column geometry, metadata, empty state, navigation, and player-hook checks passed.")

# UI polish regressions
assert "g_search_index==13" in source
assert "g_search_index>=8&&g_search_index<=12" in source
assert "g_search_overlay" in source and "search_activate" in source
assert 'text(fb,164,105,"SEARCH"' not in source
assert 'text(fb,337,105,"PROFILE"' not in source
assert "compact_stats" in source and "draw_ellipsis" in source
assert "layout_video_text(v);" in source and "font_renderer_measure(candidate,24)" in source
assert "g_show_debug_hud" in source and "g_default_quality" in source
# Account and updater settings must fit above the shared footer and be controller reachable.
assert 'const char *labels[6]={"Safe-Area Margins","Playback Debug HUD","Default Video Quality","YouTube Account","App Updates","About / Version"};' in source
assert 'const char *descriptions[6]' in source
assert 'g_setting_selected=(g_setting_selected+5)%6' in source
assert 'g_setting_selected=(g_setting_selected+1)%6' in source
assert '#include "google_oauth.h"' in source
assert 'smarttube_oauth_start();' in source
assert 'smarttube_oauth_snapshot(&oauth)' in source
assert 'start_update_check();' in source
assert 'update_check_worker' in source
assert 'body=(char *)malloc(65536u);' in source
assert 'smarttube_release_metadata_http_get(body,65536u,&body_size,&http_status);' in source
assert 'free(body);' in source
assert 'CHECKING...' in source

assert 'start_update_download();' in source
assert 'update_download_worker' in source
assert 'READY TO INSTALL' in source
assert 'DOWNLOADING %u%%' in source
assert '"%.10s 0x%08X"' in source and "failure_stage" in source, "updater must expose the transport failure stage and raw error code"
settings_render = source[source.index('char update_value[64];'):source.index('text(fb,main_x,132,"Settings"', source.index('char update_value[64];'))]
assert settings_render.index('snprintf(update_value') < settings_render.index('values[4]=update_value'), "Settings must initialize updater status before publishing the values array"
assert 'values[4]=update_value;' in settings_render
assert 'if(g_update_checking) snprintf(update_value,sizeof(update_value),"CHECKING...");' not in settings_render, "busy download state must not be mislabeled as a metadata check"
assert 'PREPARING DOWNLOAD' in source and 'DOWNLOADING %u%%' in source, "download phase/progress labels must remain visible"
assert 'UPDATE_TEMP_PATH "/data/SmartTubePS4/update.pkg.part"' in source
assert 'UPDATE_FINAL_PATH "/data/SmartTubePS4/update.pkg"' in source
assert 'pkg_magic[4]={0x7f,0x43,0x4e,0x54}' in source
assert 'READY TO INSTALL' in source
assert 'smarttube_release_asset_http_download' in source
assert 'sceHttpsEnableOption(template_id, 0xA5u)' in transport
assert 'release_stage_set(failure_stage, failure_stage_cap, "SEND")' in transport
assert 'release_stage_set(failure_stage, failure_stage_cap, "REDIR_HDR")' in transport
assert 'release_stage_set(failure_stage, failure_stage_cap, "STREAM")' in transport
assert '0x08u | 0x10u' not in transport, "do not force PS4 TLS certificate-date checks on the GitHub release CDN"
assert 'scePthreadMutexLock(&g_network_mutex);' in source
settings_first_y = 232
settings_row_step = 110
settings_row_height = 88
settings_last_bottom = settings_first_y + 5 * settings_row_step + settings_row_height
assert settings_last_bottom == 870
assert settings_last_bottom < 914 < macro("TV_FOOTER_Y")
print("PS4 TV UI polish regression checks passed.")

# Premium 1080p redesign checks: font assets, hierarchy, theme, hero, and unified footer.
assert '#include "font_renderer.h"' in source
assert 'font_renderer_init("/app0/assets/Roboto.ttf")' in source
assert "draw_ambient_glow(fb)" not in source
assert "draw_hero_banner(fb,main_x,132" in source and "int shelf_first=hero?1+row*3" in source
assert "hero=(g_search_index==0 && g_selected==0 && !g_search_overlay)" in source
assert "font_renderer_measure(candidate,24)>TV_CARD_WIDTH-52" in source
assert "rgb(11,13,17)" in source and "rgb(24,26,32)" in source
assert "rgb(255,0,51)" in source and "rgb(38,42,52)" in source
assert "font_renderer_draw" in Path("native/src/font_renderer.c").read_text(encoding="utf-8")
assert "#define STB_TRUETYPE_IMPLEMENTATION" in Path("native/src/font_renderer.c").read_text(encoding="utf-8")
assert "static const uint8_t font[44][5]" not in source
assert "TV_FOOTER_Y + 54" in source
assert "stb_truetype.h" in Path("native/src/font_renderer.c").read_text(encoding="utf-8")
assert 'assets/Roboto.ttf' in Path("pkg.gp4").read_text(encoding="utf-8")
assert "assets/Roboto-OFL.txt" in Path("pkg.gp4").read_text(encoding="utf-8")
assert "draw_round_rect(fb,main_x,982" in source
assert "draw_round_rect(fb,main_x,yy,1412,88,16" in source
assert "draw_round_rect(fb,x+2,y+2,w-4,h-4,16" in source
print("Premium 1080p UI redesign checks passed.")

# Cinema UI polish regressions
main_source = source
assert "const int shelf_y[2]={226,620};" in main_source
assert 'sanitize_display_text(v->title,sizeof(v->title),item->title[0]?item->title:"YOUTUBE VIDEO");' in main_source
assert 'sanitize_display_text(v->channel,sizeof(v->channel),item->channel);' in main_source
assert "static void sanitize_display_text(" in main_source
assert "if(c>=0x80 || c<0x20 || c==0x7f) continue;" in main_source
assert "if(c=='#' && n && out[n-1]!=' ' && n+1<cap) out[n++]=' ';" in main_source
assert "clean_video_text" not in main_source
assert "thumb_texture" in main_source and "draw_card_texture" in main_source
assert "hero_texture" in main_source and "draw_texture_sized(fb,x+2,y+2,art_w-4,h-4,hero_texture)" in main_source
assert "make_scaled_texture(decoded,width,height,388,216)" in main_source
assert "THUMB_CACHE_MAGIC" in main_source and "thumbnail_cache_load(job.video_id" in main_source
assert "thumbnail_cache_save(job.video_id,texture,hero_texture)" in main_source
assert "float top=a+(b-a)*wx,bot=d+(e-d)*wx;" in main_source
assert "thumbnail_cache_load" not in main_source[main_source.rindex("static void render(void)"):], "disk cache reads must stay out of render()"
assert "rgb(11,13,17)" in main_source and "rgb(24,26,32)" in main_source
assert "kw=88,gap=9" in main_source
assert "selected?rgb(45,49,58)" in main_source
font_source = Path("native/src/font_renderer.c").read_text(encoding="utf-8")
assert "g_font_sizes[FONT_SIZE_COUNT]={18,24,34,44}" in font_source
assert 'text_clipped(fb,main_x+22,yy+5,labels[k],4' in source
assert 'text_clipped(fb,main_x+22,yy+50,descriptions[k],3' in source
assert 'draw_ellipsis(fb,main_x+1412-304,yy+31,values[k],2' in source
update_worker_start = source.index("static void *update_check_worker")
update_worker_end = source.index("static void start_update_check", update_worker_start)
update_worker_source = source[update_worker_start:update_worker_end]
assert 'body=(char *)malloc(65536u);' in update_worker_source
assert 'free(body);' in update_worker_source
assert 'char body[65536]' not in update_worker_source
worker_start = main_source.index("static void *thumbnail_worker_main")
worker_end = main_source.index("static int thumbnail_worker_start", worker_start)
worker_source = main_source[worker_start:worker_end]
assert "thumbnail_cache_load(job.video_id" in worker_source
assert "thumbnail_cache_save(job.video_id,texture,hero_texture)" in worker_source
assert "compact_stats(v->views,v->views_compact" in source
assert "item->views_compact" in source and "item->published_compact" in source
assert "draw_wrapped_clipped" not in source, "title wrapping must be prepared before render()"
decode_publish = worker_source[worker_source.index("smarttube_thumbnail_decode_jpeg"): ]
assert decode_publish.index("make_card_texture(decoded,width,height)") < decode_publish.index("scePthreadMutexLock(&g_thumb_mutex)"), "thumbnail texture scaling must not hold the shared render mutex"
print("Cinema UI spacing, original text preservation, larger type, focus frame, compact keyboard, and thumbnail texture cache checks passed.")

# Settings cinema theme and PS4-local clock regressions
assert '"Choose default playback resolution"' in source
assert 'TimeTable local_dt;' in source
assert 'sceRtcGetCurrentClockLocalTime(&local_dt)' in source
assert '#include <orbis/Rtc.h>' in source
assert '-lSceRtc' in Path("Makefile").read_text(encoding="utf-8")
assert 'time(NULL)' not in source and 'localtime(&now)' not in source
assert 'rgb(11,13,17)' in source and 'rgb(11,13,17)' in source
assert 'rgb(38,42,52)' in source
assert 'pill_fill=rgb(13,43,27)' in source
assert 'pill_fill=rgb(62,46,24)' in source
assert 'yy=232+k*110' in source
assert 'yy+50,descriptions[k]' in source
assert 'main_x,876,1412,100' in source
assert 'main_x+20,886,' in source
assert 'oauth.user_code,5' in source
print("Settings cinema theme, status badge colors, row spacing, and PS4 local RTC checks passed.")

assert "sceHttpsEnableOption(template_id, 0xA5u)" in transport
assert "for (hop = 0; hop < 4; ++hop)" in transport
assert "response_len = (uint64_t)response_len_native" in transport
assert "[UPDATE HTTP] failed rc=0x%08X status=%d url=%s" in transport
assert "stream->last_error = got" in transport

# v2.11.3 neutral cinema theme and collapsible 10-foot navigation.
assert "#define TV_SIDEBAR_ROW_START 250" in source
assert "#define TV_SIDEBAR_ROW_STEP 54" in source
assert "sidebar_w=g_focus_sidebar?TV_SIDEBAR_WIDTH:72" in source
assert "if(g_focus_sidebar)text(fb,112,yy+14,g_nav_labels[col],2,fg)" in source
assert "draw_pill(fb,1190,52,240,54" in source
assert "rgb(11,13,17)" in source and "rgb(24,26,32)" in source and "rgb(38,42,52)" in source
assert "rgb(148,163,184)" in source and "rgb(255,0,51)" in source
assert "pill_border=rgb(34,197,94)" in source
assert "pill_text=rgb(245,158,11)" in source
assert "draw_profile_avatar(fb,main_x+1048,yy+44,20" in source
assert 'SMARTTUBE_APP_VERSION "2.11.3"' in Path("native/src/app_version.h").read_text(encoding="utf-8")
assert "VERSION := 2.11.3" in Path("Makefile").read_text(encoding="utf-8")

assert "draw_circle(fb,x+19,y+thumb_h+44,19" in source
assert "channel_initial[2]={g_videos[idx].channel[0],0}" in source
assert "draw_texture_bilinear(fb,ix+1,iy+1,iw-2,ih-2" in source
assert "rows_to_draw=hero?1:2;" in source
assert "hero?420:shelf_y[row]" in source

assert "draw_translucent_round_rect(fb,bx,by,bw,28,14,rgb(0,0,0),210)" in source
assert "cx*cx+cy*cy>=corner*corner" in source[source.index("static void draw_card_texture"):source.index("static void draw_texture_bilinear")]
assert "draw_texture_bilinear" in source and "font_renderer_measure(candidate,24)>TV_CARD_WIDTH-52" in source

assert "sanitize_display_text(clean_profile_name,sizeof(clean_profile_name),profile.channel_name)" in source
assert 'SIGNED IN AS %.72s",clean_profile_name' in source
