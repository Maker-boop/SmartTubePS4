# Prebuilt SmartTube WPE runtime → standalone PS4 PKG

## Why this is a separate pipeline

`.github/workflows/build.yml` remains the native C/framebuffer PKG workflow and is not changed by this work. The WPE packaging workflow is `.github/workflows/build-wpe-pkg.yml`: it packages an already-built SmartTube-compatible PS4 runtime with the pinned OpenOrbis v0.5.1 toolchain container. It does not compile WebKit.

The existing `.github/workflows/wpe-ps4-build.yml` is the expensive source-build path on a provisioned `wpe-ps4` self-hosted runner. When it completes, it exports a reusable runtime archive named:

`SmartTubePS4-WPE-runtime-vXX.YY.tar.gz`

That archive contains the four compiled PS4 processes, the WPE runtime data tree, PRX modules, and a manifest identifying the exact OrbisWeb source and the compiled SmartTube host/feed bridge.

## Required runtime bundle contract

The package-only workflow accepts either:

- A public HTTPS release-asset URL and its SHA-256; or
- The GitHub Actions run ID of a successful source-build run, whose artifact is named `SmartTubePS4-WPE-PS4-XX.YY`.

For the Actions-artifact route, the workflow downloads the runtime archive and checksum directly from the earlier run using the repository Actions read permission. This avoids downloading and re-uploading a potentially very large runtime archive just to pass it between workflows.

The archive must contain:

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

1. Selects exactly one runtime source: a checksummed HTTPS archive or a previous Actions run artifact.
2. Downloads the archive and verifies its SHA-256 before extraction.
3. Rejects unsafe archive paths, symbolic links, and special files.
4. Checks the runtime manifest, four process binaries, ICU, fonts, TLS certificates, WebKit extension data, and SmartTube page.
5. Overlays the current SmartTube UI and this repository's `sce_sys/icon0.png`.
6. Uses the OpenOrbis v0.5.1 container's `PkgTool.Core` and PS4 sample PRX modules to create `sce_sys/param.sfo`, enumerate the staged files in GP4, and build a standalone PS4 fake-PKG.
7. Uploads the PKG, checksum, and runtime manifest as a GitHub Actions artifact.

The WPE package uses title ID `STBP00001` and app version `03.00` by default. This is a replacement application identity for the native SmartTube package, not a second app with a different title ID.

## Running the package-only workflow

After a successful source-build run has uploaded its runtime artifact:

1. Open **Actions → Package SmartTubePS4 WPE runtime (prebuilt) → Run workflow**.
2. Leave the HTTPS URL and SHA-256 inputs empty.
3. Enter the source-build Actions run ID.
4. Enter the source-build version used in its artifact name (for example `03.00`).
5. Choose the final package version and run.

Alternatively, provide both the direct HTTPS URL and SHA-256 and leave the source run ID empty. The workflow rejects mixed or incomplete source selections.

The package-only workflow does not require a self-hosted runner or a WebKit source checkout. It uses the pinned `openorbisofficial/toolchain:v0.5.1` Docker image.

## Current asset availability / build gate

The repository does not contain a SmartTube-compatible prebuilt WPE runtime archive by default. Public OrbisWeb releases are complete upstream browser PKGs, not a verified SmartTube host/feed-bridge binary bundle, and are not safe substitutes.

The first archive must be produced by running `.github/workflows/wpe-ps4-build.yml` on a provisioned `[self-hosted, linux, x64, wpe-ps4]` runner. That runner needs the documented persistent PS4/WPE build environment, at least 24 GiB RAM and 160 GiB free disk, with 32–64 GiB RAM and 200 GiB+ SSD recommended. A stock GitHub-hosted runner does not satisfy this build's preflight requirements. The source workflow is manual and requires reviewed WebKit and Mesa commit SHAs matching the runner's checked-out source trees.

Once that source-build run completes, the package-only workflow can consume its runtime archive directly from the Actions artifact; no public release upload is required.

## Validation limits

The synthetic fixture in CI exercises the archive contract only; it is not a PS4 executable and does not produce a fake PKG. A successful package workflow proves that a supplied, checksummed bundle was staged and packaged. It does not prove installation, firmware compatibility, YouTube playback, audio/video decoding, or controller behavior on a physical PS4. Those remain on-console acceptance tests.
