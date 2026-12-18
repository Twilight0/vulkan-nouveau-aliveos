#version 450
layout(push_constant) uniform PC { float id; float z; float fz; } pc;
layout(location=0) out vec4 o;
layout(depth_greater) out float gl_FragDepth;
void main() {
    o = vec4(floor(pc.id) / 255.0, 0.0, 0.0, 1.0);
    gl_FragDepth = pc.fz;
}
