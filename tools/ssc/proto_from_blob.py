"""Extract the embedded sns_registry.proto descriptor from libssc.so.

Protobuf's generated C++ code embeds the serialized FileDescriptorProto, which
starts with field 1 (name) as a length-delimited string.  Find that and decode
just enough of the descriptor to print message/field numbers.
"""
import sys

data = open(sys.argv[1], "rb").read()
needle = b"sns_registry.proto"
pos = data.find(needle)
if pos < 0:
    print("descriptor not found")
    sys.exit(1)
# The string is preceded by the tag (0x0a) and its length byte.
start = pos - 2
if data[start] != 0x0A or data[start + 1] != len(needle):
    start = pos - 1
    if data[start] != 0x0A:
        print("unexpected descriptor layout at", pos)
        sys.exit(1)
blob = data[start:start + 4096]

def varint(buf, i):
    shift = 0
    val = 0
    while True:
        b = buf[i]
        i += 1
        val |= (b & 0x7F) << shift
        if not b & 0x80:
            return val, i
        shift += 7

def fields(buf):
    i = 0
    out = []
    while i < len(buf):
        try:
            key, i = varint(buf, i)
        except IndexError:
            break
        num, wire = key >> 3, key & 7
        if wire == 0:
            val, i = varint(buf, i)
        elif wire == 2:
            ln, i = varint(buf, i)
            val = buf[i:i + ln]
            i += ln
        elif wire == 5:
            val = buf[i:i + 4]
            i += 4
        elif wire == 1:
            val = buf[i:i + 8]
            i += 8
        else:
            break
        out.append((num, wire, val))
    return out

TYPE = {1: "double", 2: "float", 3: "int64", 4: "uint64", 5: "int32",
        6: "fixed64", 7: "fixed32", 8: "bool", 9: "string", 10: "group",
        11: "message", 12: "bytes", 13: "uint32", 14: "enum", 15: "sfixed32",
        16: "sfixed64", 17: "sint32", 18: "sint64"}
LABEL = {1: "optional", 2: "required", 3: "repeated"}

top = fields(blob)
print("file:", [v for n, w, v in top if n == 1][0].decode())
for num, wire, val in top:
    if num == 4:
        msg = fields(val)
        name = [v for n, w, v in msg if n == 1][0].decode()
        print(f"\nmessage {name} {{")
        for n2, w2, v2 in msg:
            if n2 == 2:
                f = fields(v2)
                fname = ""
                fnum = 0
                flabel = "optional"
                ftype = ""
                for n3, w3, v3 in f:
                    if n3 == 1:
                        fname = v3.decode()
                    elif n3 == 3:
                        fnum = v3
                    elif n3 == 4:
                        flabel = LABEL.get(v3, str(v3))
                    elif n3 == 5:
                        ftype = TYPE.get(v3, str(v3))
                    elif n3 == 6:
                        ftype = v3.decode().split(".")[-1]
                print(f"  {flabel} {ftype} {fname} = {fnum};")
            elif n2 == 3:
                nested = fields(v2)
                nname = [v3 for n3, w3, v3 in nested if n3 == 1]
                if nname:
                    print(f"  message {nname[0].decode()} {{")
                    for n3, w3, v3 in nested:
                        if n3 == 2:
                            f = fields(v3)
                            d = {}
                            for n4, w4, v4 in f:
                                if n4 == 1:
                                    d["name"] = v4.decode()
                                elif n4 == 3:
                                    d["num"] = v4
                                elif n4 == 4:
                                    d["label"] = LABEL.get(v4, str(v4))
                                elif n4 == 5:
                                    d["type"] = TYPE.get(v4, str(v4))
                                elif n4 == 6:
                                    d["type"] = v4.decode().split(".")[-1]
                            print(f"    {d.get('label','optional')} {d.get('type','?')} "
                                  f"{d.get('name','?')} = {d.get('num','?')};")
                    print("  }")
        print("}")
    elif num == 5:
        en = fields(val)
        name = [v for n, w, v in en if n == 1]
        if name:
            print(f"\nenum {name[0].decode()} {{")
            for n2, w2, v2 in en:
                if n2 == 2:
                    v = fields(v2)
                    d = {}
                    for n3, w3, v3 in v:
                        if n3 == 1:
                            d["name"] = v3.decode()
                        elif n3 == 2:
                            d["number"] = v3
                    print(f"  {d.get('name','?')} = {d.get('number','?')};")
            print("}")
