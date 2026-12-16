#version 450
layout(push_constant) uniform PC { vec4 p; } pc;
layout(location=0) out float vdepth;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    float z = pc.p.z;
    vdepth = z;
    gl_Position = vec4(p * 2.0 - 1.0, z * 2.0 - 1.0, 1.0);
}
