# AvPlayer frame diagnostic probe

This build adds a diagnostic-only probe for the reverse-engineered 64-bit AvPlayer frame ABI. It does not submit decoded video to VideoOut or audio to AudioOut.

## ABI declarations

The 40-byte SceAvPlayerFrameInfo and 104-byte SceAvPlayerFrameInfoEx layouts are cross-checked against independent shadPS4 and fpPS4 implementations. The function declarations use the corroborated bool return convention. These are reverse-engineered declarations, not Sony's published typed SDK ABI; the OpenOrbis v0.5.1 header still exposes these exports as untyped declarations.

Compile-time assertions check structure sizes and key offsets, including pData at 0, timeStamp at 16, and details at 24. The extended video metadata's pitch offset is also checked.

## HUD probe behavior

- Prefers sceAvPlayerGetVideoDataEx when the symbol is available; otherwise falls back to sceAvPlayerGetVideoData.
- Counts calls and successful frames separately.
- Displays width, height, timestamp, pitch, luma/chroma bit-depth metadata, and the first 16 bytes at pData.
- Displays a calculated Y-plane/UV-plane boundary candidate. This is a diagnostic candidate only: the code does not dereference that offset.
- Calls sceAvPlayerGetAudioData and displays call/frame counts, channel count, sample rate, and reported byte size.
- Does not read audio payload bytes.

The metadata does not identify NV12 versus planar YUV420P, and it does not provide a verified pixel-format enum or a documented allocation length. Therefore the HUD reports bit depth/pitch and a candidate plane offset but does not claim a definitive format. The probe samples only the first 16 bytes after a successful video-data call and sanity-checks dimensions.

## Output safety gate

VideoOut framebuffer conversion/submission and AudioOut port creation/output remain disabled. Do not infer buffer ownership/lifetime, plane strides, pixel format, PCM encoding, or AudioOut parameter semantics from this probe alone. Use the firmware 14.02 console results to guide the next separately reviewed implementation.
