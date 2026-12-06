# Prebuilt SmartTube WPE runtime → standalone PS4 PKG

## Why this is a separate pipeline

`.github/workflows/build.yml` remains the native C/framebuffer PKG workflow and is not changed by this work. The WPE packaging workflow is `.github/workflows/build-wpe-pkg.yml`: it downloads an already-built SmartTube-compatible PS4 runtime and packages it with the pinned OpenOrbis v0.5.1 toolchain container. It does not compile WebKit.

The existing `.github/workflows/wpe-ps4-build.yml` remains the optional, expensive source-build path on a provisioned `wpe-ps4` self-hosted runner. When it completes, it now exports a reusable runtime archive named:

`SmartTubePS4-WPE-runtime-vXX.YY.tar.gz`

That archive contains the four compiled PS4 processes, the WPE runtime data tree, PRX modules, and a manifest identifying the exact OrbisWeb source and the compiled SmartTube host/feed bridge.

## Required runtime bundle contract

The package-only workflow accepts a public HTTPS release-asset URL and its SHA-256. The archive must contain:

- `wpe-runtime-manifest.json` at its root
- `stage/eboot.bin` — WPE UI host process
- `stage/wisp-web.bin` — WebKit web process
- `stage/wisp-web-gpu.bin` — WebKit GPU process
- `stage/wisp-net.bin` — WebKit network process
- `stage/wisp/` — ICU data, CA certificates, fontconfig, Noto fonts, extension data, and `smarttube/index.html`
- `stage/fonts/` — packaged toolbar fonts

The manifest must attest:

- `schema_version: 1`
- OrbisWeb commit `5fd69213bb8f3a7174dc4cef7ed125ca0eff6de9`
- WPE WebKit `2.54.2`
- `smarttube_host_bridge: true`
- `feed_bridge: true`
- all four process binary names

Generic OrbisWeb release packages are deliberately rejected. They do not prove that the SmartTube URI scheme and feed bridge were compiled into the UI host. The current checked-in `wpe/ui/index.html` is overlaid during packaging so the fullscreen YouTube IFrame API and DualShock mappings match this repository's current source.

## What the package workflow does

1. Downloads the supplied `.tar.gz` over HTTPS and verifies the exact SHA-256 before extraction.
2. Rejects unsafe archive paths, symbolic links, and special files.
3. Checks the runtime manifest, four process binaries, ICU, fonts, TLS certificates, WebKit extension data, and SmartTube page.
4. Overlays the current SmartTube UI and this repository's `sce_sys/icon0.png`.
5. Uses the OpenOrbis v0.5.1 container's `PkgTool.Core` and PS4 sample PRX modules to create `sce_sys/param.sfo`, enumerate the staged files in GP4, and build a standalone PS4 fake-PKG.
6. Uploads the PKG, checksum, and runtime manifest as a GitHub Actions artifact.

The WPE package uses title ID `STBP00001` and app version `03.00` by default. This is a replacement application identity for the native SmartTube package, not a second app with a different title ID.

## Running the package-only workflow

After a compatible runtime bundle has been published as a GitHub Release asset:

1. Open **Actions → Package SmartTubePS4 WPE runtime (prebuilt) → Run workflow**.
2. Enter the direct HTTPS URL of `SmartTubePS4-WPE-runtime-vXX.YY.tar.gz`.
3. Enter the archive's 64-character SHA-256 from its accompanying `.sha256` file.
4. Choose the package version and run.

The workflow does not require a self-hosted runner or a WebKit source checkout. The package job uses the pinned `openorbisofficial/toolchain:v0.5.1` Docker image.

## Current asset availability / build gate

At the time this pipeline was added, this repository has **no SmartTube-compatible prebuilt WPE runtime archive or release asset**. The public OrbisWeb releases are complete upstream browser PKGs, not a verified SmartTube host/feed-bridge binary bundle, and are not safe substitutes. The package workflow's pull-request validation can pass without such an asset, but a real WPE PKG build cannot run until a compatible archive URL and its SHA-256 are supplied.

The first archive can be produced by running the existing full WPE source-build workflow on its provisioned `wpe-ps4` runner; that workflow now exports the reusable archive as well as its smoke-test PKG. Once the archive is available, attach it to a public GitHub Release (or another HTTPS asset host) and use that direct asset URL in the package workflow. No guessed URL or unverified upstream binary is hard-coded.

## Validation limits

The synthetic fixture in CI exercises the archive contract only; it is not a PS4 executable and does not produce a fake PKG. A successful package workflow proves that a supplied, checksummed bundle was staged and packaged. It does not prove installation, firmware compatibility, YouTube playback, audio/video decoding, or controller behavior on a physical PS4. Those remain on-console acceptance tests.
