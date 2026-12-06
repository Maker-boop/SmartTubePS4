# SmartTube WPE overlay

This overlay modifies the pinned OrbisWeb checkout at build time. It uses
OrbisWeb's existing WPE/WebKit process manager and renders the SmartTube shell
inside the app's own WebKit view; it does not launch the PS4 system browser.

## Implemented in source

- Registers `smarttube://` as an internal WebKit URI scheme.
- Serves `wpe/ui/index.html` from the packaged app at
  `/app0/wisp/smarttube/index.html`.
- Opens `smarttube://home` as the app's home page and disables session
  restoration for this shell.
- Runs the existing portable InnerTube request builder and parser from the WPE
  UI process. The page calls the same-origin `/api/search` endpoint; the
  bridge uses libsoup 3 asynchronous HTTPS and returns parsed video IDs/titles
  as JSON. It explicitly loads and links OrbisWeb's static OpenSSL GIO backend
  in the UI process; OrbisWeb otherwise loads that backend only in `wisp_net`.
- Renders selectable search-result cards and loads the official YouTube
  IFrame API player fullscreen in the same WebKit view. Playback uses the
  canonical `https://www.youtube.com/embed/VIDEO_ID` route with autoplay,
  fullscreen enabled, related-video restrictions, and the normal YouTube
  player controls/advertising.
- Supports WPE URL deep links of the form
  `smarttube://home?video=VIDEO_ID&title=Optional%20title`.
- Maps DualShock 4 Gamepad API buttons when exposed by WPE: Cross toggles
  play/pause, Circle exits, D-pad Left/Right and L1/R1 seek by ten seconds.
  Keyboard fallback maps Enter/Space, Escape/Backspace, and Arrow Left/Right.
- Shows an auto-hiding title/control overlay and playback progress indicator.
  The fallback link opens the corresponding official YouTube watch page in
  the same view.
- Leaves the official YouTube player's normal controls and advertising enabled.
  The overlay exempts SmartTube/YouTube pages from OrbisWeb's built-in ad
  blocking and disables OrbisWeb's built-in YouTube ad-skipping script.

The WPE bridge does not use the native PS4 SceHttp transport. It does not
extract direct media streams, inject SponsorBlock auto-skipping, or bypass
YouTube advertising.

## Apply

From the repository root after a recursive submodule checkout:

```sh
git submodule update --init --recursive
python3 tools/apply_wpe_overlay.py
```

The script is idempotent and fails closed if its upstream source anchors have
changed. It writes only inside `vendor/orbisweb`.

## Not yet implemented or verified

- Favorites, queue and persistent library state.
- Native framebuffer-to-WPE process handoff/IPC. The native grid currently
  does not launch or signal the WPE process, so Cross on a native card does
  not yet invoke this WPE deep link.
- PS4 WPE cross-compilation and complete package assembly.
- Console validation of YouTube codecs, Media Source Extensions, audio,
  cookies/login, TLS, ads, memory use and process lifecycle.

The source-validation workflow only verifies the upstream pin, overlay,
portable parser and host syntax. It is **not** a PS4 WPE build. The existing
native SmartTube PKG is also not a WPE-enabled package.

Do not distribute or install this overlay as a working WPE PKG until all
OrbisWeb processes and runtime assets have been built and the resulting
package has passed testing on the target PS4. See
[`docs/WPE_PS4_BUILD_GATE.md`](../docs/WPE_PS4_BUILD_GATE.md) for the
required toolchain inputs, build sequence and acceptance tests.
