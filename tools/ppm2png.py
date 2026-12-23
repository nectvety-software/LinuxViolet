import base64, struct, zlib, sys
raw = open('/tmp/frame5.b64','rb').read()
data = base64.b64decode(b''.join(raw.split()))
assert data[:2] == b'P6', data[:8]
# parse header
idx = 2
fields = []
while len(fields) < 3:
    while data[idx:idx+1].isspace(): idx += 1
    start = idx
    while not data[idx:idx+1].isspace(): idx += 1
    fields.append(int(data[start:idx]))
w, h, mx = fields
idx += 1
px = data[idx:idx + w*h*3]
assert len(px) == w*h*3, (len(px), w, h)
rows = b''.join(b'\x00' + px[y*w*3:(y+1)*w*3] for y in range(h))
def chunk(t, d):
    c = struct.pack('>I', len(d)) + t + d
    return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
png = (b'\x89PNG\r\n\x1a\n'
       + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
       + chunk(b'IDAT', zlib.compress(rows, 9))
       + chunk(b'IEND', b''))
open('/mnt/d/os-system/LinuxViolet/out/gateframe3.png','wb').write(png)
print('png', w, h, len(png))
