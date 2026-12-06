# AvPlayer decoded output pipeline: SDK verification gate

## What is verified in OpenOrbis v0.5.1

The v0.5.1 headers are available at:

- `include/orbis/AvPlayer.h`
- `include/orbis/VideoOut.h`
- `include/orbis/AudioOut.h`

The AvPlayer header declares the requested exports as untyped, zero-argument `void` declarations:

```c
void sceAvPlayerGetAudioData();
void sceAvPlayerGetVideoData();
void sceAvPlayerGetVideoDataEx();
```

Those declarations verify that the symbols are present in the SDK header, but they do **not** verify their C signatures, return conventions, frame structure, or ownership/lifetime rules. The project's `av_player_abi.h` currently carries reverse-engineered typed declarations; those are not typed declarations supplied by OpenOrbis v0.5.1.

The v0.5.1 AudioOut header does declare:

```c
int32_t sceAudioOutOpen(int32_t, int32_t, int32_t, uint32_t, uint32_t, uint32_t);
int32_t sceAudioOutOutput(int32_t, const void *);
int32_t sceAudioOutClose(int32_t);
```

However, the header does not document the meaning of the arguments, PCM sample format, frame size, channel layout, or buffer lifetime. The VideoOut header declares buffer registration and flip submission, which this application already uses for its UI framebuffers; it does not define how AvPlayer decoded-frame buffers should be imported or converted.

## Why decoded output is not enabled yet

Calling the reverse-engineered AvPlayer frame functions and forwarding their data directly to VideoOut/AudioOut without confirmed ABI and format information could corrupt memory, submit an invalid framebuffer, or send incorrectly formatted audio. A successful compile/link probe would only prove symbol availability, not ABI correctness or runtime behavior on firmware 14.02.

The diagnostic HUD therefore remains the safe fallback. This PR does not claim decoded video or audio output.

## Next verification needed

Before enabling the output path, verify against a trustworthy typed SDK/ABI source and/or a controlled on-console probe:

1. Exact argument and return types for `sceAvPlayerGetVideoData`, `sceAvPlayerGetVideoDataEx`, and `sceAvPlayerGetAudioData`.
2. Whether returned frame data is borrowed, when it may be released/reused, and the frame-ready/no-frame/error return values.
3. Video pixel format, plane layout, pitch/stride, crop, and supported dimensions.
4. Audio PCM encoding, sample format, channel order, sample count, and required `sceAudioOutOpen` parameters.
5. Whether VideoOut can consume the returned buffer directly or requires a copy/conversion into registered flip buffers.

Only after those checks should a separate output-pipeline change enable the AvPlayer frame/audio calls, with the diagnostic HUD retained as fallback.
