#version 450
layout(push_constant) uniform PC { float id; float z; float fz; } pc;
layout(location=0) out vec4 o;
void main() {
    float id = floor(pc.id);
    if (mod(floor(gl_FragCoord.x) * 3.0 + floor(gl_FragCoord.y) * 5.0 + id, 4.0) < 1.0)
        discard;
    o = vec4(id / 255.0, 0.0, 0.0, 1.0);
}
