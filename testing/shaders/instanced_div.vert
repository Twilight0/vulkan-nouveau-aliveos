#version 450
layout(location = 0) in vec2 in_pos;
layout(location = 1) in vec4 in_inst_color;
layout(location = 0) out vec4 out_color;

void main() {
    int slot = gl_InstanceIndex - 3;
    float x0 = -1.0 + float(slot) * 0.5;
    vec2 p = vec2(x0 + (in_pos.x * 0.5 + 0.5) * 0.5, in_pos.y);
    gl_Position = vec4(p, 0.0, 1.0);
    out_color = in_inst_color;
}
