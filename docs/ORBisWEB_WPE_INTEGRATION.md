# OrbisWeb / WPE WebKit integration milestone

Status: **source pinned; integration not yet built or runtime-tested**.

## Why this is the chosen base

SmartTubePS4's current native C framebuffer program is not a browser host. It has no DOM, JavaScript runtime, WPE platform backend, WebKit process manager, or media pipeline. Adding an iframe URL to that program cannot work.

OrbisWeb already ports WPE WebKit 2.54.2 to PS4 and supplies the PS4-specific runtime around it: process launch/IPC, WPE platform/display/input, GPU presentation, memory management, GStreamer/FFmpeg media, and package scripts. Reusing that working PS4 port is substantially safer than trying to bolt WebKit onto the small framebuffer shell.

## Pinned upstream source

- Repository: https://github.com/iHaiDeeZ/OrbisWeb
- Pinned commit: `5fd69213bb8f3a7174dc4cef7ed125ca0eff6de9`
- Upstream license: GPL-2.0-or-later (plus separately licensed dependencies; retain all notices).
- Source is recorded as a Git submodule at `vendor/orbisweb`.

The submodule pin is deliberate: it preserves upstream history and makes the exact source revision auditable. It does not copy or modify upstream files.

## Integration strategy

**Do not embed WPE into the existing `main_ps4.c` framebuffer loop.** Replace the native shell with the OrbisWeb app/runtime as the application base, then port SmartTube's feed and catalog features into that shell.

1. Build OrbisWeb unchanged from the pinned revision using its documented WSL + ps4-kit pipeline. Verify its own PKG before changing the UI.
2. Create a SmartTube app target from the upstream app target, retaining the WebKit, WPE process manager, platform backend, memory/runtime, media and input layers.
3. Port SmartTube's feed client as a native service. Keep network work off the UI thread; expose results to the UI through a bounded message/data model.
4. Replace the browser start page and browser chrome with SmartTube navigation: Home, Search, Library, Queue, Favorites, and Player.
5. Keep the official YouTube embedded player in a WPE web view. Preserve YouTube's player controls, required identification/referrer behavior, and ads. Do not use stream extraction or ad/sponsor circumvention.

### YouTube embedded-player identity

The SmartTube home page is served from a custom `smarttube://` URI, which is not a valid HTTPS app identity for YouTube's embedded-player requirements. The overlay therefore hooks WebKit's `resource-load-started` signal and sets the `Referer` header on YouTube and YouTube-nocookie requests to `https://stbp00001/`. `STBP00001` is the package's PS4 `TITLE_ID` from its SFO metadata. This follows YouTube's documented requirement to identify an app distributed through an alternative channel using its installed app ID. The header implementation still requires validation against the pinned WPE WebKit headers and an actual YouTube playback test on PS4; it is not yet proof that YouTube accepts the identity.
6. Package with a new app version while preserving a clear rollback path to the native v2.9 shell.

## First UI migration targets

The upstream files most likely to be adapted are:

- `app/src/ui/main.cpp` — application entry and UI lifecycle
- `app/src/ui/browser.cpp` / `browser.h` — browser chrome, tabs and page navigation
- `app/src/ui/pages.cpp` / `pages.h` — page/view composition
- `app/src/ui/platform.cpp` / `platform.h` — PS4 platform services
- `app/src/ui/process_manager.cpp` / `process_manager.h` — WebKit child-process startup
- `app/src/child/child_main.cpp` — WebKit child process entry
- `app/CMakeLists.txt`, `app/build.sh`, and `scripts/build-*.sh` — cross-build and packaging

The SmartTube home screen should be a first-party native WPE page/view, not a browser address bar pointed at a hosted website. Video playback should use the official YouTube embed in a dedicated player view.

## Build constraints and gates

The upstream build is a large cross-build: ps4-kit, GLib/libsoup/ICU and other dependencies, Mesa, WPE WebKit, and the PS4 application. Its documentation reports a shared flexible-memory budget of roughly 448 MiB for the app and local processes. This is not compatible with simply linking the full engine into the current tiny C target.

Required gates before calling this a working SmartTube build:

- [ ] Build the pinned upstream OrbisWeb PKG unchanged.
- [ ] Confirm the app starts on the target PS4 firmware/hardware.
- [ ] Build a renamed SmartTube shell with no browser address bar/homepage.
- [ ] Confirm the SmartTube home view renders and controller navigation works.
- [ ] Confirm official YouTube embedded playback, including audio/video, controls, and required ads.
- [ ] Check memory use, process cleanup, and repeated player open/close cycles.
- [ ] Verify final PKG contents and install/test it on hardware.

A green compile alone does not prove console compatibility or YouTube playback.

## License/compliance gate

OrbisWeb's application code is GPL-2.0-or-later and bundles components with their own licenses. Before distributing a derivative SmartTubePS4 package, add the required GPL license/source notices and preserve all third-party notices and corresponding source availability. Do not silently mix the upstream GPL application code into a differently licensed closed-source distribution.

## Current status

This branch only pins the upstream source and documents the integration plan. It does **not** yet replace the SmartTube UI, compile WPE, or produce a SmartTube PKG. The next implementation step is to establish a reproducible build of the pinned OrbisWeb source before changing any UI code.
