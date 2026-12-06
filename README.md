# SmartTubePS4

An open-source SmartTube-style client for the PlayStation 4, written in C against the
[OpenOrbis PS4 toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain) and packaged as a
`.pkg` you can install on a homebrew-enabled console.

This is an early milestone, not a working YouTube client. **v2.9** is a native UI shell: it boots
straight into the `libSceVideoOut` framebuffer, polls a DualShock 4 through `libScePad`, and brings
up `libSceAudioOut` and `libSceNet` so later milestones have real audio and network paths to build on.
There is no video decoding, no playback and no ad blocking yet — see [Limitations](#limitations).

## Download v2.9

Grab the release here:

**https://github.com/Maker-boop/SmartTubePS4/releases/tag/v2.9**

The asset is **`SmartTubePS4-v2.9.pkg`** (about 6.3 MB).

Title ID: `STBP00001` — Content ID: `IV0000-STBP00001_00-SMARTTUBEPS42900`

## Install and run

You need a PS4 with homebrew enabled (a jailbroken console running a homebrew enabler). How you
install a `.pkg` depends on your firmware and on which homebrew loader/enabler you run — the loaders
differ from firmware to firmware, so use the install method your loader documents:

1. Copy `SmartTubePS4-v2.9.pkg` to the console — usually onto a USB drive or by transferring it to
   the console's storage.
2. Install the package with your loader's package installer (the same flow you use for any other
   homebrew `.pkg` on your setup).
3. Launch **SmartTube PS4** from the PS4 home screen.

## What you see on screen

The app takes over the display and draws its own 1080p screen (no system UI, no SDL):

- **SMARTTUBE PS4 — V2.9 DEV BUILD** at the top.
- A **DualShock 4 input** panel. When a pad is picked up through `libSceUserService` / `libScePad` it
  reads **CONTROLLER READY** (otherwise **CONTROLLER WAIT**).
- **PRESS CROSS** changes to **CROSS PRESSED** while you hold **CROSS** — that is live button input.
- **OPTIONS EXIT** — press **OPTIONS** on the controller to quit back to the home screen.

The screen redraws at roughly 60 Hz.

## Build locally

### Prerequisites

- The OpenOrbis PS4 toolchain, with `OO_PS4_TOOLCHAIN` pointing at it. The released toolchain
  (v0.5.4 or newer) is recommended — the CI Docker image currently ships v0.5.1.
- `clang` and `ld.lld` (the toolchain's own versions are fine).
- `PkgTool.Core`, which ships inside the toolchain at `$OO_PS4_TOOLCHAIN/bin/linux/`.
- `create-fself`. The released toolchain ships one at `$OO_PS4_TOOLCHAIN/bin/linux/create-fself`.
  If yours does not, build [OpenOrbis/create-fself](https://github.com/OpenOrbis/create-fself) `v1.3`
  from source and drop the binary at `.tools/create-fself` in this repository — the Makefile looks
  there first, then falls back to the toolchain.

### Build the package

```sh
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis-PS4-Toolchain
make
```

`make` compiles `native/src/main_ps4.c`, links it against the Sce stubs it uses
(`libSceUserService`, `libSceVideoOut`, `libScePad`, `libSceAudioOut`, `libSceNet`), converts the ELF
to `eboot.bin` with `create-fself`, generates `sce_sys/param.sfo` with `PkgTool.Core`, copies the
`libc.prx` / `libSceFios2.prx` modules into `sce_module/`, and builds:

```
IV0000-STBP00001_00-SMARTTUBEPS42900.pkg
```

That is the same package that is published as `SmartTubePS4-v2.9.pkg` in the release. `make clean`
removes the build output and the generated files.

### Build in CI

The GitHub Actions workflow (`.github/workflows/build.yml`) builds the same way inside the
`openorbisofficial/toolchain` container and uploads the package as the `SmartTubePS4-v2.9-PKG`
artifact on every push to `main`.

## Native AvPlayer diagnostic test

On the video grid, press **Square** to open the remote Big Buck Bunny source. In the diagnostic view, press **Triangle** to test the bundled `/app0/assets/test.mp4` H.264/AAC clip. The screen reports how many times the `fileReplacement.open` callback was entered and how many opens succeeded. This verifies source opening and position updates only; decoded video/audio output is still not connected to the display/audio devices.

## Limitations

- **Never booted on a real console.** The build and the packaging are verified — CI compiles, links
  and produces a `.pkg` — but nobody has installed and run this package on PS4 hardware yet. A green
  build is not proof of boot compatibility. If you run it, the result is the useful data point.
- **UI shell only.** v2.9 draws a status screen and reads the controller. There is no YouTube
  content, no playback, no video decoding, no SponsorBlock and no ad blocking. The audio and network
  libraries are initialised but nothing is played over them.
- **Net init is unchecked.** The CI container ships OpenOrbis v0.5.1, older than v0.5.4, so the
  return value of the `libSceNet` initialisation is not checked and a network failure would pass
  silently. This is a known gap to close with a toolchain bump.
- **No settings, no persistence.** Nothing is saved between runs.
