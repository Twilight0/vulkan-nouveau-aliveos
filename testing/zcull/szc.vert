#version 450
layout(push_constant) uniform PC { float id; float z; float fz; } pc;
void main() {
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, pc.z, 1.0);
}
