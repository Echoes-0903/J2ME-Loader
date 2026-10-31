"""Regenerate synthetic ADPCM fixtures and independent FFmpeg PCM references.

Usage: python j2me-lib/tools/generate_adpcm_fixtures.py /path/to/ffmpeg
FFmpeg is an offline test-data generator, never a runtime or test dependency.
"""
import math
import struct
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1] / "src/test/resources/audio/adpcm"


def chunk(tag, payload, endian="<"):
    return tag + struct.pack(endian + "I", len(payload)) + payload + (
        b"\0" if endian == "<" and len(payload) % 2 else b"")


def wav(codec, channels, rate, block_align, data, samples):
    fmt = struct.pack("<HHIIHH", codec, channels, rate, rate, block_align, 4)
    if codec in (0x11, 0x69):
        fmt += struct.pack("<HH", 2, 1 + (block_align - 4 * channels) * 2 // channels)
    body = b"WAVE" + chunk(b"JUNK", b"odd") + chunk(b"fmt ", fmt)
    body += chunk(b"fact", struct.pack("<I", samples)) + chunk(b"data", data)
    return b"RIFF" + struct.pack("<I", len(body)) + body


def mmf(channels, rate_code, data):
    track = bytes([0, 0, ((channels - 1) << 7) | 0x10 | rate_code, 0, 0, 0])
    track += chunk(b"Atsq", b"\0\0", ">") + chunk(b"Awa\x01", data, ">")
    body = chunk(b"CNTI", b"\0" * 5, ">") + chunk(b"OPDA", b"", ">")
    body += chunk(b"ATR\x00", track, ">") + b"\0\0"  # CRC is not used for decoding.
    return b"MMMD" + struct.pack(">I", len(body)) + body


def ima_block(channels, number, payload_size=8):
    header = b"".join(struct.pack("<hBB", (1 if c == 0 else -1) * (number * 7000 - 12000),
                                  (number * 23 + c * 11) % 89, 0) for c in range(channels))
    payload = bytes((n * 71 + number * 53 + 0x17) & 255 for n in range(payload_size * channels))
    return header + payload


def run(ffmpeg, *args):
    subprocess.run([ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y", *map(str, args)],
                   check=True)


def main(ffmpeg):
    ROOT.mkdir(parents=True, exist_ok=True)
    for channels, label in [(1, "mono"), (2, "stereo")]:
        blocks = b"".join(ima_block(channels, n) for n in range(3))
        (ROOT / f"ima-{label}.wav").write_bytes(wav(0x11, channels, 16000, 12 * channels, blocks, 47))
        tail = ima_block(channels, 0) + ima_block(channels, 1, 4)
        (ROOT / f"ima-{label}-tail.wav").write_bytes(wav(0x11, channels, 16000, 12 * channels, tail, 26))
        data = bytes((n * 53 + n // 11) & 255 for n in range(8193))
        (ROOT / f"yamaha-{label}.wav").write_bytes(
            wav(0x20, channels, 16000, channels, data, len(data) * 2 // channels - 1))
    (ROOT / "ima-alias.wav").write_bytes(wav(0x69, 1, 16000, 12, ima_block(1, 0), 17))
    (ROOT / "ima-unknown-length.wav").write_bytes(wav(0x11, 1, 16000, 12, ima_block(1, 0), 0))
    for channels, rate_code in [(1, 0), (1, 1), (1, 2), (2, 3), (2, 4)]:
        data = bytes((n * 29 + n // 7) & 255 for n in range(521))
        (ROOT / f"yamaha-{channels}-{rate_code}.mmf").write_bytes(mmf(channels, rate_code, data))

    # A high-frequency component checks that downsampling does not just discard samples.
    for frequency in [1000, 12000]:
        pcm = b"".join(struct.pack("<h", round(16000 * math.sin(2 * math.pi * frequency * n / 44100)))
                       for n in range(4410))
        source = ROOT / f"tone-{frequency}.s16le.tmp"
        source.write_bytes(pcm)
        try:
            run(ffmpeg, "-f", "s16le", "-ar", 44100, "-ac", 1, "-i", source,
                "-c:a", "adpcm_yamaha", ROOT / f"yamaha-tone-{frequency}.wav")
        finally:
            source.unlink()

    for source in sorted(ROOT.iterdir()):
        if source.suffix not in (".wav", ".mmf"):
            continue
        trim = []
        if source.suffix == ".wav":
            data = source.read_bytes()
            pos = 12
            while pos + 8 <= len(data):
                size = struct.unpack_from("<I", data, pos + 4)[0]
                if data[pos:pos + 4] == b"fact" and size >= 4:
                    samples = struct.unpack_from("<I", data, pos + 8)[0]
                    if samples not in (0, 0xffffffff):
                        trim = ["-af", f"atrim=end_sample={samples}"]
                    break
                pos += 8 + size + (size & 1)
        run(ffmpeg, "-i", source, *trim, "-c:a", "pcm_s16le", "-f", "s16le", source.with_suffix(".s16le"))
        run(ffmpeg, "-i", source, *trim, "-ar", 16000, "-c:a", "pcm_u8", "-f", "u8", source.with_suffix(".u8"))
    print(subprocess.check_output([ffmpeg, "-version"], text=True).splitlines()[0])


if __name__ == "__main__":
    main(sys.argv[1])
