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
| WPE WebKit | WPE WebKit 2.54.2 plus every ordered patch in vendor/orbisweb/patches/webkit |
| Mesa | ps4-kit source on ps4-kit branch; OrbisWeb worktree on wisp-egl with Zink commits and Mesa patch |
| Dawn | OrbisWeb worktree on wisp branch, based on Dawn v20261120.121236 plus pinned DEPS and PS4 patches |

Do not silently advance any pin. A pin change requires a reviewed update and clean build.

## Runner requirements

Use a dedicated Linux x86_64 Ubuntu 22.04/24.04 or WSL2 Ubuntu runner. A stock GitHub-hosted runner is not the target: the build needs persistent multi-stage source/build caches and the custom OpenOrbis PS4 toolchain.

Recommended capacity: 32-64 GiB RAM, 200 GiB or more free SSD, and 8+ CPU cores. The preflight hard minimum is 24 GiB RAM and 160 GiB free. Start with WISP_JOBS=4 on a 32 GiB host. Upstream reports WebCore compile processes can use 1-3 GiB each. Keep build trees on the Linux filesystem, not a mounted Windows drive.

## Required runner layout

- ~/ps4-kit — exact ps4-kit checkout, with OrbisWeb patch applied and toolchain built
- ~/ps4kit-build — kit build output, host tools, PS4 sysroot, and kit Mesa source
- ~/wisp — symlink to this repository's vendor/orbisweb checkout
- ~/wisp-build — persistent WPE dependency, Mesa, WebKit, sysroot, logs, and package build tree
- ~/pschrome-build/src/icu and ~/pschrome-build/build/icu-host — native ICU source and host tools expected by upstream dependency build

The preflight also enforces the WebKit wisp, Mesa wisp-egl, Dawn wisp, and kit Mesa ps4-kit branches. The workflow manifest records the exact commit SHA of each source tree so a build can be reproduced from the same inputs. The runner must have the host tools required by upstream (CMake, Ninja, Meson, Python 3, pkg-config, Git, Clang/LLVM 21, and documented dependencies). The kit toolchain bootstrap must be completed before workflow execution.

tools/wpe-build-preflight.sh checks source pins, patch state, directories/tools, RAM, disk, cross-file, and overlay markers. It stops before multi-hour compilation if requirements are not met.

## Build sequence

The manual workflow .github/workflows/wpe-ps4-build.yml is restricted to a self-hosted runner labelled wpe-ps4. It runs:

1. Validate pinned source and provisioned ps4-kit.
2. Run portable upstream setup-tree.sh.
3. Build static dependency sysroot.
4. Build Mesa EGL/GLES/Zink.
5. Build GStreamer/FFmpeg media stack.
6. Build Dawn for the WebGPU-enabled GPU process.
7. Build and pack standard WebKit.
8. Build and pack the GPU WebKit variant.
9. Fetch Noto fonts and apply the SmartTube overlay.
10. Build/package all four PS4 executables and runtime assets.
11. Verify staged PS4 executables/assets and upload the PKG, source manifests, build manifest, and logs.

The upstream app build/package scripts link and stage all four processes. A package is rejected if a process or required runtime asset is missing. The verifier checks non-empty staged binaries and records their file types; it does not assume a PS4 SELF wrapper has plain ELF magic.

## Running it

After a self-hosted runner has been registered with this repository and labelled wpe-ps4, open Actions → Build SmartTubePS4 WPE PS4 package → Run workflow. Choose a version such as 02.90. Keep the runner home and wisp-build between runs or builds restart from scratch.

This workflow is manual and self-hosted. It does not use GitHub's small hosted runners or install/patch a toolchain from an unverified source.

## Acceptance and limits

A green workflow proves cross-compilation and package staging only. It does not prove installation, firmware compatibility, or YouTube playback. Console testing remains required for startup, controller input, TLS, audio/video codecs, cookies, official YouTube embed, normal ads/controls, memory, and process cleanup.

The initial package keeps upstream OrbisWeb title/content identity so the runtime port can be validated before changing app identity. Branding/title/content-ID changes and final SmartTube distribution packaging are a separate gate. Preserve GPL-2.0-or-later and all dependency notices/source obligations.
