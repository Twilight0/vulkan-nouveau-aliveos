#version 450
#extension GL_ARB_shader_viewport_layer_array : enable
layout(location = 0) flat out uint layer_out;
void main() {
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    gl_Layer = 1;
    layer_out = 1;
}
