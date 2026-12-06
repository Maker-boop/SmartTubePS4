# SmartTubePS4 WPE port audit

Audit date: 2026-12-05

Pinned upstream: `iHaiDeeZ/OrbisWeb` at
`5fd69213bb8f3a7174dc4cef7ed125ca0eff6de9`.

This is a source-level integration audit. It is not a claim that OrbisWeb has
been compiled, launched, or tested on a console from this repository.

## 1. What the upstream app actually builds

OrbisWeb is not a library that can be linked into the current C framebuffer
program. Its `app/CMakeLists.txt` defines four PS4 executables:

- `wisp`: the UI process, packaged as `eboot.bin`
- `wisp_web`: WebKit's web process
- `wisp_web_gpu`: the GPU-rendering web process
- `wisp_net`: WebKit's network process

The package script stages all four binaries plus ICU data, fonts, TLS
certificates, WebKit resources, and other runtime data. The UI starts WebKit's
web and network processes as local processes through
`WPEProcessManager` and the project's process handoff code. Copying only
`eboot.bin`, or linking a single WPE library into the current native target,
would therefore be incomplete.

The upstream UI entry point calls `wisp::browser_run()`. The browser owns
WebKit views/tabs, input routing, frame presentation, and navigation. The WPE
platform implementation is coupled to that UI and its shared-memory frame
pipeline.

## 2. What SmartTubePS4 already has

The existing native app contains a portable InnerTube request-body builder and
response parser:

- `native/src/innertube.c`
- `native/src/innertube.h`
- `native/src/feed.c`
- `native/src/feed.h`

The feed parser is platform-independent C99. The PS4-specific `sceNet`,
`sceSsl`, and `sceHttp` callbacks have now been moved out of the framebuffer
main into:

- `native/src/ps4_http_transport.c`
- `native/src/ps4_http_transport.h`

`native/src/main_ps4.c` now consumes the transport through
`smarttube_http_transport()`, and calls
`smarttube_http_transport_shutdown()` during exit. The Makefile includes the
new transport object. This refactor passed the OpenOrbis native build and
produced a PKG, but it has not yet been tested on a console.

The current native `main()` still owns framebuffer allocation/presentation,
DualShock input, feed result storage, and native list rendering. It must not be
linked into OrbisWeb's UI target.

## 3. Verified WPE integration seam

Source inspection at the pinned commit found a concrete path for an
in-app SmartTube surface without launching the PS4 system browser:

1. Keep OrbisWeb's WPE process/runtime and `browser_run()` as the foundation.
2. Add a dedicated URI scheme such as `smarttube://` alongside the existing
   `orbisweb://` and `wisp://` registrations in `setup_webkit()`.
3. Route `smarttube://home`, `smarttube://search`, and a playback route
   through a SmartTube page handler. The existing `serve_wisp_page()`
   demonstrates the WebKit URI-scheme response mechanism, using
   `webkit_uri_scheme_request_finish()` with a memory-backed stream.
4. Use the existing WebKit view and WPE frame/input pipeline. The first
   integration should replace OrbisWeb's default home destination and browser
   chrome with SmartTube branding/navigation; it must not open a second browser
   or invoke the PS4 system browser.
5. Connect the existing portable `feed.c` / `innertube.c` code to the page
   using a bounded data bridge. Titles and IDs are untrusted input: HTML-escape
   text and JSON-encode values; never concatenate titles into executable
   JavaScript.
6. Load the official YouTube embed/player in that same WPE view, with visible
   player controls and YouTube-required advertising intact.

This is an integration seam identified in source, not a completed port. The
upstream `browser.cpp` has existing navigation, tabs, and toolbar behavior, so
SmartTube branding/full-screen behavior must be intentionally adapted rather
than assumed to happen automatically.

## 4. Playback and ad-policy guardrails

The pinned OrbisWeb source includes browser ad-blocking and YouTube-specific
behavior. In particular, its page-load path calls
`ext::set_tab_adblock()`, and `add_page_scripts()` installs YouTube media
capability limits. The README also advertises YouTube ad skipping.

SmartTube's product path explicitly opts out of OrbisWeb's built-in ad
blocking for the SmartTube home tab and YouTube hosts. The overlay also disables
the upstream YouTube ad-skipping script. Do not add scripts that suppress or
skip advertisements, and do not extract direct media streams. Keep the official
player controls and advertising behavior. User-installed extensions may still
apply their own content rules and should be reviewed separately. Codec/height compatibility tuning may only be considered if it does
not bypass the official player or alter ad behavior, and must be validated on
the console.

## 5. Compatibility, build, and licensing risks

- The upstream project documents WSL + its custom `ps4-kit` cross-toolchain,
  plus dependency, Mesa, WebKit, and app build stages. The SmartTube source
  validation workflow does not perform these builds.
- The upstream README says its browser was tested on PS4 Pro firmware 14.00
  and original PS4 firmware 13.52. That is not proof of compatibility with
  every console model or firmware, including this project's target firmware.
- The upstream app documents a 448 MiB default flexible-memory pool and a
  seven-local-process limit. SmartTube's page/feed/player behavior must be
  tested against those limits.
- YouTube playback in WPE must be validated on-console for codec support,
  DRM/EME requirements, cookies, TLS, user-agent behavior, remote-control
  input, audio output, and memory use. A page loading successfully is not proof
  that video playback works.
- OrbisWeb is GPL-2.0-or-later and contains separately licensed dependencies.
  Preserve notices and meet the applicable corresponding-source obligations
  before distributing a combined package.

## 6. Current milestone status

| Milestone | Status |
|---|---|
| Pin upstream OrbisWeb source | Done |
| Verify pinned source and build entry points in CI | Done |
| Audit upstream process and package structure | Done (source inspection) |
| Extract PS4 HTTP transport from framebuffer main | Done (native CI build passed) |
| Connect InnerTube parser to WPE UI | Source bridge added using async libsoup; compile and console test pending |
| Add SmartTube internal WPE URI page | Home route and same-origin async search API added; overlay CI passed (not compiled) |
| Replace browser home/chrome with SmartTube UI | SmartTube home page and result cards; full browser chrome redesign pending |
| Integrate official YouTube playback with ads/controls intact | Official iframe embed added; player/ad behavior still requires PS4 validation |
| Build all OrbisWeb processes and package | Pending |
| Test on a jailbroken PS4 | Pending |

No WPE-enabled SmartTube PKG should be published as a release until the full
multi-process package builds and is tested on the target console.
