# Reproducible WPE PS4 build environment

Status: runner contract and gated workflow added. No WPE binary or PKG has been built yet.

## Important: the existing PKG workflow is not the WPE build

The repository's regular `.github/workflows/build.yml` workflow still builds the
native C/framebuffer application using the OpenOrbis toolchain and the root
`Makefile`. Its `SmartTubePS4-v2.9.1-PKG` artifact is a native-app package,
not an OrbisWeb/WPE package. A successful run of that workflow must never be
reported as proof that WebKit, the four WPE processes, the SmartTube WPE page,
or the WPE runtime assets were built.

Only `.github/workflows/wpe-ps4-build.yml`, running on a provisioned
`[self-hosted, linux, x64, wpe-ps4]` runner, is intended to produce the
four-process WPE package. Until that workflow completes successfully and its
artifact is inspected, there is no WPE-enabled SmartTube PS4 PKG.

## First deliverable

The first output is an upstream-runtime smoke-test PKG built from the pinned OrbisWeb source with the SmartTube overlay applied. It must contain four PS4 executables:

- eboot.bin — WPE UI process
- wisp-web.bin — WebKit web process
- wisp-web-gpu.bin — WebKit GPU web process
- wisp-net.bin — WebKit network process

It must also contain ICU data, fonts, fontconfig, CA certificates, WebKit resources, extension resources, and wisp/smarttube/index.html. This first package retains upstream OrbisWeb title/content identity. It is a runtime integration test, not the final branded SmartTube PKG.

## Immutable source pins

| Input | Required revision |
|---|---|
| OrbisWeb | 5fd69213bb8f3a7174dc4cef7ed125ca0eff6de9 |
| ps4-kit | a4f7bfb54a08f6a217cc7129800b60078052e3ad |
| ps4-kit patch | vendor/orbisweb/patches/ps4-kit/ps4-kit-wisp.patch from pinned OrbisWeb |
| WPE WebKit | Exact reviewed commit SHA required as the `webkit_sha` workflow input; ordered local patches are separately hashed |
| Mesa | Exact reviewed commit SHA required as the `mesa_sha` workflow input; Zink/local changes are separately hashed |

Do not silently advance any pin. A pin change requires a reviewed update and clean build.

## Runner requirements

Use a dedicated Linux x86_64 Ubuntu 22.04/24.04 or WSL2 Ubuntu runner. A stock GitHub-hosted runner is not the target: the build needs persistent multi-stage source/build caches and the custom OpenOrbis PS4 toolchain.

Recommended capacity: 32-64 GiB RAM, 200 GiB or more free SSD, and 8+ CPU cores. The preflight hard minimum is 24 GiB RAM and 160 GiB free. Start with WISP_JOBS=1 and WISP_MEDIA_JOBS=1; increase only after measuring peak memory on the actual host. The upstream scripts note that individual WebCore compile processes can use 1-3 GiB, and its media build has a separate concurrency setting that defaults to six—both settings must be controlled to make a low-memory build genuinely serial. Keep build trees on the Linux filesystem, not a mounted Windows drive.

## Required runner layout

- ~/ps4-kit — exact ps4-kit checkout, with OrbisWeb patch applied and toolchain built
- ~/ps4kit-build — kit build output, host tools, PS4 sysroot, and kit Mesa source
- ~/wisp — symlink to this repository's vendor/orbisweb checkout
- ~/wisp-build — persistent WPE dependency, Mesa, WebKit, sysroot, logs, and package build tree
- ~/pschrome-build/src/icu and ~/pschrome-build/build/icu-host — native ICU source and host tools expected by upstream dependency build

The preflight enforces the WebKit wisp, Mesa wisp-egl, and kit Mesa ps4-kit branches. The manual WPE workflow also requires full 40-character WebKit and Mesa commit SHAs and refuses to build unless the persistent source worktrees match those exact values. Record the reviewed SHAs from the provisioned runner before starting a build; do not guess them. Local patches and untracked source files are independently captured in the source-file manifests. A Dawn checkout is not required for the first playback-focused workflow because it does not compile or link WebGPU. The workflow manifest records the exact commit SHA of each source tree it actually compiles so a build can be reproduced from the same inputs. The runner must have the host tools required by upstream (CMake, Ninja, Meson, Python 3, pkg-config, Git, Clang/LLVM 21, and documented dependencies). The kit toolchain bootstrap must be completed before workflow execution.

tools/wpe-build-preflight.sh checks source pins, patch state, directories/tools, RAM, disk, cross-file, and overlay markers. It stops before multi-hour compilation if requirements are not met.

## Build sequence

The manual workflow .github/workflows/wpe-ps4-build.yml is restricted to a self-hosted runner labelled wpe-ps4. It runs:

1. Validate pinned source and provisioned ps4-kit.
2. Run portable upstream setup-tree.sh.
3. Build static dependency sysroot and verify that the static OpenSSL GIO archive exports the exact `g_io_openssl_load` entry point used by the pinned OrbisWeb build.
4. Build Mesa EGL/GLES/Zink.
5. Build GStreamer/FFmpeg media stack.
6. Build and pack standard WebKit with media support.
7. Build and pack the GPU WebKit variant with JavaScript JIT and WebGL enabled, but WebGPU/Dawn disabled.
8. Fetch Noto fonts and apply the SmartTube overlay.
9. Build/package all four PS4 executables and runtime assets.
10. Verify staged PS4 executables/assets and upload the PKG, source manifests, build manifest, and logs.

The upstream app build/package scripts link and stage all four processes. A package is rejected if a process or required runtime asset is missing. The verifier checks non-empty staged binaries and records their file types; it does not assume a PS4 SELF wrapper has plain ELF magic.


## First-build feature profile

The first WPE package is optimized for the SmartTube YouTube playback path, not for every browser API exposed by upstream OrbisWeb:

- Keep the GStreamer/FFmpeg media stack, HTML video, Media Source Extensions, and Web Audio enabled. These are retained for the official YouTube embedded player.
- Keep the GPU WebKit variant, ANGLE/WebGL, and JavaScript JIT enabled.
- Disable WebGPU in the GPU WebKit configuration (WISP_WEBKIT_WEBGPU=0) and skip the Dawn build. WebGPU is not required by the SmartTube page or the YouTube iframe playback path. The upstream app's CMake logic detects Dawn/WebGPU as optional and only links the WebGPU integration when its build artifacts and flags are present.
- The workflow checks that WebGL remains enabled and that the WebGPU implementation flag is absent from the GPU WebKit CMake cache. The build manifest records this feature profile.

This removes the Dawn/Tint build stage and avoids compiling WebGPU implementation code into the GPU WebKit variant. It does **not** remove the major WebKit or media compilation costs, and it does not make the measured 4-core/15-GiB/87-GiB GitHub-hosted runner satisfy the existing 24-GiB/160-GiB preflight minimum. No WPE build is claimed until the dedicated workflow actually runs and its output is inspected.

## Running it

After a self-hosted runner has been registered with this repository and labelled wpe-ps4, open Actions → Build SmartTubePS4 WPE PS4 package → Run workflow. Choose a version such as 02.90, set jobs to 1 initially, and enter the reviewed 40-character WebKit and Mesa commit SHAs that match the runner's existing source worktrees. The workflow refuses missing or mismatched SHAs. Keep the runner home and wisp-build between runs or builds restart from scratch.

The full source-build workflow is now present on `main` as `.github/workflows/wpe-ps4-build.yml`, but it remains manual and requires the provisioned `wpe-ps4` self-hosted runner. It is not the package-only workflow.

For packaging already-built PS4 WPE binaries without compiling WebKit again, use `.github/workflows/build-wpe-pkg.yml`. It accepts a public HTTPS URL and SHA-256 for a SmartTube-compatible runtime bundle, then packages it in the pinned OpenOrbis v0.5.1 Docker image. The source-build workflow exports that reusable runtime bundle when it completes. See [WPE_RUNTIME_BUNDLE.md](WPE_RUNTIME_BUNDLE.md) for the required archive layout and manifest. No compatible runtime asset URL is currently available, so the package-only workflow can validate its pipeline on pull requests but cannot produce a real WPE PKG until that asset is published.

The native `.github/workflows/build.yml` remains a separate, unchanged native C/framebuffer PKG workflow.

## Feed bridge safety and TLS registration

The feed bridge now reads the HTTPS response as 16 KiB asynchronous stream chunks into a pre-reserved 1 MiB buffer. It rejects a response before appending any chunk that would exceed the limit; it no longer calls the convenience API that buffers the entire response before checking its size.

The TLS load call was audited against the pinned OrbisWeb dependency script. That script builds glib-networking 2.80.1's static OpenSSL backend and explicitly documents the application's `g_io_openssl_load(NULL)` registration call. Therefore the earlier suspicion that passing NULL was inherently invalid was not supported by the actual upstream build design. The WPE build now checks the resulting static archive for the expected symbol before linking the app. This is a symbol-presence check, not a substitute for a successful PS4 link and runtime TLS test.

## Acceptance and limits

A green workflow proves cross-compilation and package staging only. It does not prove installation, firmware compatibility, or YouTube playback. Console testing remains required for startup, controller input, TLS, audio/video codecs, cookies, official YouTube embed, normal ads/controls, memory, and process cleanup.

The initial package keeps upstream OrbisWeb title/content identity so the runtime port can be validated before changing app identity. Branding/title/content-ID changes and final SmartTube distribution packaging are a separate gate. Preserve GPL-2.0-or-later and all dependency notices/source obligations.
