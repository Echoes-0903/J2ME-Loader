These synthetic WAV/MMF files exercise IMA ADPCM and Yamaha ADPCM, including
stereo interleaving, block resets, short final blocks, odd RIFF chunk sizes,
`fact` sample counts, and SMAF audio-track sample rates.

The `.s16le` and `.u8` files are independent PCM references produced with FFmpeg
7.1 (gyan.dev essentials build). `.s16le` preserves the source sample rate;
`.u8` uses 16 kHz. No FFmpeg binary or library is required to run the tests or app.
WAV references are trimmed to their declared `fact` sample counts: FFmpeg's CLI
otherwise retains the unused padding samples of the final ADPCM block.

To regenerate the fixtures from the repository root:

```text
python j2me-lib/tools/generate_adpcm_fixtures.py /path/to/ffmpeg
```

Decoding must match reference PCM exactly. The streaming windowed-sinc
resampler is compared separately with FFmpeg's resampler, including a 12 kHz
tone at a 44.1 kHz source rate to detect aliasing when converting to 16 kHz.
