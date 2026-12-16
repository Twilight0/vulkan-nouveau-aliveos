#version 450
#extension GL_ARB_shader_viewport_layer_array : enable
layout(location = 0) flat in uint layer_in;
layout(location = 0) out vec4 color;
void main() {
    color = layer_in == 1 ? vec4(1.0, 0.0, 0.0, 1.0) : vec4(0.0, 1.0, 0.0, 1.0);
}
