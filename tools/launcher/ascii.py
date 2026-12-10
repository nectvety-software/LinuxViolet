"""Coarse ASCII view of a PPM snapshot: layout sanity check without a display."""
import sys

RAMP = " .:-=+*#%@"


def read_ppm(path):
    data = open(path, "rb").read()
    fields = []
    i = 0
    while len(fields) < 4:
        while data[i:i + 1].isspace():
            i += 1
        j = i
        while not data[j:j + 1].isspace():
            j += 1
        fields.append(data[i:j])
        i = j
    i += 1
    return int(fields[1]), int(fields[2]), data[i:]


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "home.ppm"
    cols = int(sys.argv[2]) if len(sys.argv) > 2 else 96
    w, h, rgb = read_ppm(path)
    ox, oy, cw_, ch_ = 0, 0, w, h
    if len(sys.argv) > 6:
        ox, oy, cw_, ch_ = (int(v) for v in sys.argv[3:7])
    cw = max(1, cw_ // cols)
    ch = cw * 2
    rows = ch_ // ch
    for ry in range(rows):
        line = ""
        for rx in range(cols):
            tot = 0
            n = 0
            for y in range(oy + ry * ch, oy + ry * ch + ch, 4):
                base = y * w * 3
                for x in range(ox + rx * cw, ox + rx * cw + cw, 3):
                    o = base + x * 3
                    tot += rgb[o] + rgb[o + 1] + rgb[o + 2]
                    n += 1
            v = tot // (n * 3) if n else 0
            line += RAMP[min(len(RAMP) - 1, v * len(RAMP) // 256)]
        print(line)


if __name__ == "__main__":
    main()
