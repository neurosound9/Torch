"""Turns the dictionary of an example made by aaf-example.py into src/aaf/Template.cpp.

    python aaf-template.py example.aaf ../src/aaf/Template.cpp
"""
import struct
import sys
import zlib
import aaf2

out = bytearray()
with aaf2.open(sys.argv[1]) as f:
    for storage, _, streams in f.cfb.walk("/"):
        path = storage.path()
        if path.startswith("/Header-2/Content-3b03/"):
            continue                    # the project itself
        content = path == "/Header-2/Content-3b03"
        name = path.encode()
        kept = [s for s in streams if not (content and s.name.endswith("index"))]
        out += struct.pack("<H", len(name)) + name
        out += storage.class_id.bytes_le if storage.class_id else bytes(16)
        out += struct.pack("<H", len(kept))
        for s in kept:
            data = s.open("r").read()
            out += struct.pack("<H", len(s.name)) + s.name.encode() + struct.pack("<I", len(data)) + bytes(data)

packed = zlib.compress(bytes(out), 9)
with open(sys.argv[2], "w") as f:
    f.write("// Made by tools/aaf-template.py. The dictionary that has to be in every AAF file, compressed.\n")
    f.write("namespace nd::aaf\n{\nextern const unsigned char dictionary[];\nextern const int dictionarySize;\n")
    f.write("const int dictionarySize = %d;\nconst unsigned char dictionary[] =\n{\n" % len(packed))
    for i in range(0, len(packed), 32):
        f.write("    " + ",".join(str(b) for b in packed[i:i + 32]) + ",\n")
    f.write("};\n}\n")
print(len(out), "bytes,", len(packed), "compressed")
