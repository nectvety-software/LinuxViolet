#!/usr/bin/env python3
"""Extract fontdata_8x16 from the kernel into font8x16.h."""
import re, sys

src = sys.argv[1] if len(sys.argv) > 1 else "/root/lineageos-src/kernel/xiaomi/sm6150/lib/fonts/font_8x16.c"
out = sys.argv[2] if len(sys.argv) > 2 else "font8x16.h"

text = open(src, "r", errors="replace").read()
m = re.search(r"fontdata_8x16\s*=\s*\{(.*?)\n\};", text, re.S)
body = m.group(1) if m else text[text.find("fontdata_8x16"):]
# strip comments
body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
body = re.sub(r"//.*", "", body)
vals = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})", body)]
if len(vals) < 4096:
    sys.exit("expected 4096 bytes, got %d" % len(vals))
vals = vals[:4096]

with open(out, "w") as f:
    f.write("/* generated from kernel font_8x16.c */\n")
    f.write("static const unsigned char font8x16[4096] = {\n")
    for i in range(0, 4096, 16):
        f.write(",".join("0x%02x" % v for v in vals[i:i+16]) + ",\n")
    f.write("};\n")
print("wrote", out, len(vals), "bytes")
