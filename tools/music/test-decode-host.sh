#!/bin/sh
# Host test for the music decoders (WAV variants, plus FLAC/Ogg when samples
# are available: NV_TEST_OGG=… NV_TEST_FLAC=… NV_TEST_MP3=…).
#
#   bash tools/music/test-decode-host.sh
set -e
cd "$(dirname "$0")/../.."

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

python3 - <<'PY'
import struct, math

def write_wav(name, bits, ch, rate=44100, frames=4410, fmt=1):
    n = frames * ch
    data = bytearray()
    for i in range(frames):
        v = math.sin(2 * math.pi * 440 * i / rate) * 0.5
        for _ in range(ch):
            s = int(round(v * (2 ** (bits - 1) - 1)))
            if bits == 8:
                data.append(max(0, min(255, s + 128)))
            elif bits == 16:
                data += struct.pack('<h', s)
            elif bits == 24:
                data += struct.pack('<i', s)[:3]
            elif bits == 32 and fmt == 3:
                data += struct.pack('<f', v * 0.5)
            elif bits == 32:
                data += struct.pack('<i', s)
    block = ch * bits // 8
    fmt_chunk = struct.pack('<HHIIHH', fmt, ch, rate, rate * block, block, bits)
    body = b'WAVE' + b'fmt ' + struct.pack('<I', len(fmt_chunk)) + fmt_chunk
    body += b'data' + struct.pack('<I', len(data)) + bytes(data)
    with open(name, 'wb') as f:
        f.write(b'RIFF' + struct.pack('<I', len(body)) + body)

write_wav('wav16.wav', 16, 2)
write_wav('wav8.wav', 8, 1)
write_wav('wav24.wav', 24, 2)
write_wav('wavf32.wav', 32, 2, fmt=3)
with open('broken.flac', 'wb') as f:
    f.write(b'fLaC' + b'\x00' * 128)
PY

gcc -O1 -Wall -Wextra -I tools/music -I "$OLDPWD/tools/music" \
	-o /tmp/nv_dectest "$OLDPWD/tools/music/test-decode-host.c" \
	"$OLDPWD/tools/music/decode.c" "$OLDPWD/tools/music/stb_vorbis_impl.c" -lm

/tmp/nv_dectest
