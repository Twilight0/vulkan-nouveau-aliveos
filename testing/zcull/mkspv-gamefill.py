#!/usr/bin/env python3
"""Turn the vk-gamefill SPIR-V binaries into vk-gamefill-spv.h, mirroring
mkspv.py but with the vk_gamefill_ prefix."""
import pathlib

here = pathlib.Path(__file__).parent
out = []
for name, src in [
    ("vert", "vk-gamefill.vert"),
    ("frag_big", "vk-gamefill-frag-big"),
    ("frag_small", "vk-gamefill-frag-small"),
    ("frag_tex", "vk-gamefill-frag-tex"),
    ("frag_pressure", "vk-gamefill-frag-pressure"),
]:
    data = (here / f"{src}.spv").read_bytes()
    out.append(f"static const unsigned char vk_gamefill_{name}_spv[] = {{")
    for i in range(0, len(data), 12):
        out.append("\t" + ",".join(f"0x{b:02x}" for b in data[i:i + 12]) + ",")
    out.append("};")
    out.append(
        f"static const unsigned int vk_gamefill_{name}_spv_len = {len(data)};\n"
    )
(here / "vk-gamefill-spv.h").write_text("\n".join(out))
