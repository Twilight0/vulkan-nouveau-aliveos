#!/usr/bin/env python3
"""Turn the SPIR-V binaries glslangValidator wrote next to the shaders into
szc-spv.h: one `static const unsigned char szc_<name>_spv[]` array and a
`szc_<name>_spv_len` per shader.  Called by make; reads from stdin's directory
of its own accord so it can be run from anywhere."""
import pathlib

here = pathlib.Path(__file__).parent
out = []
for name in ["vert", "flat", "depth_any", "depth_less", "depth_greater", "discard"]:
    data = (here / f"szc-{name.replace('_', '-')}.spv").read_bytes()
    out.append(f"static const unsigned char szc_{name}_spv[] = {{")
    for i in range(0, len(data), 12):
        out.append("\t" + ",".join(f"0x{b:02x}" for b in data[i:i + 12]) + ",")
    out.append("};")
    out.append(f"static const unsigned int szc_{name}_spv_len = {len(data)};\n")
(here / "szc-spv.h").write_text("\n".join(out))
