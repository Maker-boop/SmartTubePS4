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

The feed parser is platform-independent C99. However, the current
`native/src/main_ps4.c` combines several concerns in one file:

- framebuffer allocation and presentation
- DualShock input
- PS4 network, TLS, and HTTP initialization
- the `feed_transport_t` callbacks
- feed result storage and native list rendering

The current feed transport uses PS4 `sceHttp` APIs. It should be extracted
from the framebuffer main loop before it is reused in the WPE-based UI. The
native framebuffer `main()` must not be linked into OrbisWeb's UI target.

## 3. Recommended integration seam

The lowest-risk port is to retain OrbisWeb's process/runtime and replace only
its user-facing browser experience in stages:

1. **Keep the WPE runtime intact.** Preserve the upstream process manager,
   memory management, WPE platform, and package layout.
2. **Extract the SmartTube feed service.** Move the transport callbacks and
   feed lifecycle into a small C module with explicit init, fetch, and cleanup
   functions. Keep `feed.c` and `innertube.c` independent of UI code.
3. **Add a SmartTube internal page.** Use OrbisWeb's existing WebKit view and
   URI-scheme/page-serving mechanisms for a SmartTube home/search page. Do not
   start another browser process or launch the PS4 system browser.
4. **Connect results to the page.** Pass video IDs and titles through a
   bounded, escaped data interface; do not interpolate untrusted titles into
   executable JavaScript or raw HTML.
5. **Add official playback.** Load the official YouTube embed/player in the
   existing WPE view, with user-visible player controls and YouTube-required
   advertising intact. Do not enable upstream ad-skipping behavior in the
   SmartTube product path, and do not extract direct media streams.
6. **Package all runtime pieces.** Preserve the three child/UI executable
   relationship, ICU/font/certificate assets, app metadata, and upstream
   license notices/source obligations.

## 4. Important compatibility and risk checks

- The upstream project documents WSL + its custom `ps4-kit` cross-toolchain,
  plus dependency, Mesa, WebKit, and app build stages. The GitHub source
  validation workflow does not perform these builds.
- The upstream README says its browser was tested on PS4 Pro firmware 14.00
  and original PS4 firmware 13.52. That is not proof of compatibility with
  every console model or firmware, including this project's target.
- The upstream app documents a 448 MiB default flexible-memory pool and a
  seven-local-process limit. SmartTube's additional page/feed/player behavior
  must be tested against those limits.
- YouTube playback in WPE must be validated on-console for codec support,
  DRM/EME requirements, cookies, TLS, user-agent behavior, remote-control
  input, audio output, and memory use. A page loading successfully is not proof
  that video playback works.
- OrbisWeb's README advertises YouTube ad skipping. SmartTube's intended
  official-player path must not inherit that behavior; preserve the official
  player's controls and ads.
- OrbisWeb is GPL-2.0-or-later and contains separately licensed dependencies.
  Preserve notices and meet the applicable corresponding-source obligations
  before distributing a combined package.

## 5. Current milestone status

| Milestone | Status |
|---|---|
| Pin upstream OrbisWeb source | Done |
| Verify pinned source and build entry points in CI | Done |
| Audit upstream process and package structure | Done (source inspection) |
| Extract SmartTube feed service from framebuffer main | Not started |
| Add SmartTube internal WPE page | Not started |
| Integrate official YouTube embed | Not started |
| Build all OrbisWeb processes and package | Not started |
| Test on a jailbroken PS4 | Not started |

No WPE-enabled SmartTube PKG should be published as a release until the full
multi-process package builds and is tested on the target console.
