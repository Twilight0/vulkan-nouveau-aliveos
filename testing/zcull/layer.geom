#version 450
#extension GL_ARB_shader_viewport_layer_array : enable
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
layout(location = 0) flat in uint layer_in[3];
layout(location = 0) flat out uint layer_out;
void main() {
    gl_Layer = 1;
    for (int i = 0; i < 3; i++) {
        gl_Position = gl_in[i].gl_Position;
        layer_out = layer_in[i];
        EmitVertex();
    }
    EndPrimitive();
}
