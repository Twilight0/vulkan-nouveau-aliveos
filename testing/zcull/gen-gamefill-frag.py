#!/usr/bin/env python3
"""Generate the vk-gamefill fragment shaders: long FFMA chains with
int/float converts shaped like the captured CoD2 monster shader
(~77% ffma/fmul/fadd, ~12% f2f), plus a textured variant."""
import pathlib

here = pathlib.Path(__file__).parent

CHAIN = """\
    v0 = fma(v0, vec4({a:.8f}), v1);
    v1 = fma(v1, vec4({b:.8f}), v0);
    v0 = fma(v0 * {c:.8f}, vec4({d:.8f}), v1 * {e:.8f});
    acc += dot(v0, v1);
    iv = ivec4(v0 * 91.0) + ivec4(v1 * 57.0);
    v0 += vec4(iv) * vec4({f:.8f});
"""

TEXCHAIN = """\
    v0 = fma(v0, vec4({a:.8f}), v1);
    samp = texture(tex, (v0.xy + v1.zw) * 0.37 + vec2({g:.8f}));
    v1 = fma(v1 + samp, vec4({b:.8f}), v0);
    v0 = fma(v0 * {c:.8f}, vec4({d:.8f}), v1 * {e:.8f});
    acc += dot(v0, v1);
"""


def emit(n, tex_every):
    lines = []
    k = 0
    for i in range(n):
        a = 0.31 + 0.001 * ((i * 7) % 50)
        b = 1.7 + 0.002 * ((i * 13) % 50)
        c = 0.53 + 0.001 * ((i * 3) % 50)
        d = -2.2 - 0.003 * ((i * 11) % 50)
        e = 0.11 + 0.001 * ((i * 5) % 50)
        f = 0.004 + 0.0001 * ((i * 17) % 20)
        if tex_every and i % tex_every == 0:
            lines.append(TEXCHAIN.format(a=a, b=b, c=c, d=d, e=e, g=0.01 * (i % 9)))
        else:
            lines.append(CHAIN.format(a=a, b=b, c=c, d=d, e=e, f=f))
        k += 1
    return "\n".join(lines)


HDR = """#version 450
layout(push_constant) uniform PC { vec4 p; } pc;
layout(location=0) in float vdepth;
layout(location=0) out vec4 o;
layout(depth_any) out float gl_FragDepth;
%s
void main() {
    vec4 v0 = vec4(gl_FragCoord.xy * 0.0013, pc.p.x * 0.0007, pc.p.y * 0.0011);
    vec4 v1 = vec4(pc.p.z, pc.p.w, v0.z, v0.w);
    float acc = 0.0;
    ivec4 iv;
    vec4 samp;
%s
    gl_FragDepth = vdepth;
    o = vec4(v0.xy + v1.xy, acc * 0.001 + v0.z, 1.0);
}
"""

(here / "vk-gamefill-frag-big.frag").write_text(HDR % ("", emit(220, 0)))
(here / "vk-gamefill-frag-small.frag").write_text(HDR % ("", emit(60, 0)))
(here / "vk-gamefill-frag-tex.frag").write_text(
    HDR % ("layout(binding=0) uniform sampler2D tex;", emit(120, 7))
)
print("wrote 3 fragment shaders")


def pressure_shader():
    chains = 24
    steps = 6
    decls = "\n".join(f"    vec4 a{k} = v0 * {0.11 + k * 0.07:.4f} + v1 * {1.31 - k * 0.09:.4f};" for k in range(chains))
    body = []
    for st in range(steps):
        for k in range(chains):
            a = 0.53 + 0.001 * ((st * 8 + k) % 40)
            b = 1.71 - 0.002 * ((st * 3 + k) % 30)
            body.append(f"    a{k} = fma(a{k}, vec4({a:.6f}), a{(k + 1) % chains} * vec4({b:.6f}));")
        if st % 4 == 3:
            body.append(f"    iv = ivec4(a{st % chains}) + ivec4(a{(st + 3) % chains});")
            body.append(f"    a{st % chains} += vec4(iv) * vec4(0.00390625);")
    total = " + ".join(f"a{k}" for k in range(chains))
    return HDR % ("", decls + "\n" + "\n".join(body) + f"\n    v0 += {total};")

(here / "vk-gamefill-frag-pressure.frag").write_text(pressure_shader())
