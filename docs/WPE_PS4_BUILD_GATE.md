# WPE PS4 build gate

## Current build status

The SmartTube WPE overlay is source-validated on GitHub Actions, but it has **not**
been cross-compiled for PS4 and there is no WPE-enabled SmartTube PKG yet. The
successful native SmartTube PKG workflow is a separate build and must not be
used as evidence that WebKit is present.

The upstream OrbisWeb revision is pinned at
`5fd69213bb8f3a7174dc4cef7ed125ca0eff6de9`. Its documented build environment
is WSL/Ubuntu with the custom `ps4-kit` toolchain, not a stock Ubuntu runner.

## Required build inputs

Before enabling a PS4 WPE build job, the runner must provide and verify all of
the following:

1. The exact `ps4-kit` revision recorded by
   `vendor/orbisweb/patches/ps4-kit/BASE`, with
   `patches/ps4-kit/ps4-kit-wisp.patch` applied. This supplies clang 21,
   libc++, OpenOrbis headers/runtime, linker scripts, host tools and Mesa source.
2. The PS4-kit Mesa source at its `ps4-kit` baseline, plus OrbisWeb's Zink
   commits and `patches/mesa/wisp-egl-uncommitted.patch`.
3. WPE WebKit 2.54.2 source with every ordered patch in
   `patches/webkit/` applied. WebKit must be built with the same feature flags
   expected by the app, then packed using `scripts/pack-webkit.sh`.
4. The dependency sysroot from `scripts/build-deps.sh`, including GLib,
   libsoup, ICU, TLS, font and other static libraries. The SmartTube UI target
   must link `libgioopenssl.a` and call `g_io_openssl_load(nullptr)` because
   its asynchronous feed bridge performs HTTPS in the UI process; OrbisWeb's
   stock call in `wisp_net` does not initialize TLS in `wisp`. ICU's host tools/data
   are also required; the upstream dependency script expects the host ICU
   build at `~/pschrome-build/build/icu-host` and source at
   `~/pschrome-build/src/icu`.
5. Mesa EGL/GLES/Zink/RADV static libraries from `scripts/build-mesa.sh`.
6. Media dependencies if YouTube HTML5 playback is expected:
   `scripts/build-media.sh` and the corresponding GStreamer/FFmpeg static
   build. A successful app link without this media configuration does not
   prove video playback works.
7. Packaged Noto fonts from `scripts/get-noto-fonts.sh`, ICU data, CA bundle,
   fontconfig files, extension resources and the three WebKit child-process
   executables plus the UI executable.

The upstream scripts assume a prepared home-directory layout:
`~/ps4-kit`, `~/wisp`, `~/wisp-build`, and (for ICU host tools)
`~/pschrome-build`. The SmartTube overlay makes `setup-tree.sh` resolve its
project directory from its own location (or `WISP_PROJECT_DIR`) instead of the
upstream developer's hard-coded Windows drive path. The toolchain and large
build inputs are still mandatory; a hosted Ubuntu job cannot safely run these
scripts until those inputs and storage/toolchain requirements are provisioned
and checked.

## Required build sequence

Follow the pinned upstream instructions in `vendor/orbisweb/docs/BUILDING.md`
and the scripts themselves. At a high level:

1. Verify the kit baseline and apply the kit patch.
2. Run `scripts/setup-tree.sh`.
3. Fetch/build the dependency sysroot with `scripts/build-deps.sh`.
4. Build Mesa with `scripts/build-mesa.sh`.
5. Build WPE WebKit with `scripts/build-webkit.sh`, then run
   `scripts/pack-webkit.sh`.
6. Build the media stack if enabled and expected.
7. Build the UI/network/web/GPU app processes with `app/build.sh`.
8. Package all processes and runtime assets with `app/package.sh`.
9. Verify the PKG contains `eboot.bin`, `wisp-web.bin`,
   `wisp-web-gpu.bin`, `wisp-net.bin`, ICU data, fonts, certificates,
   WebKit resources and `wisp/smarttube/index.html`.

Do not treat the native OpenOrbis app workflow or the host syntax-check job as
a substitute for these steps.

## Runtime acceptance tests

A WPE PKG is not ready to distribute until it has been installed and tested on
the target PS4 firmware. Verify at minimum:

- App starts and the SmartTube home page loads without opening the system
  browser.
- Search completes through the asynchronous same-origin bridge.
- Result selection opens the official YouTube embedded player in the same view.
- YouTube controls, login/cookies where supported, and normal advertising work.
- Video and audio decode, seeking, pause/resume and fullscreen work.
- DualShock navigation, Back behavior, memory use and process cleanup are stable.
- No crash occurs when returning from playback or repeating searches.

The SmartTube overlay intentionally does not bypass ads or extract media
streams. The official YouTube player remains responsible for playback and its
normal controls/advertising.
