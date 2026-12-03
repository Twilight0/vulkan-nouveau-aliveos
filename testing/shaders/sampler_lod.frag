#version 450
layout(set = 0, binding = 0) uniform sampler2D texSampler;
layout(push_constant) uniform PC {
    float explicit_lod;
} pc;
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

void main() {
    if (pc.explicit_lod > 0.0)
        out_color = textureLod(texSampler, v_uv, pc.explicit_lod);
    else
        out_color = texture(texSampler, v_uv);
}
