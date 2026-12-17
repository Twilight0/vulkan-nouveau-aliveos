#version 450
#extension GL_ARB_sample_shading : require
layout(location = 0) out vec4 o;
void main()
{
   gl_FragDepth = gl_SampleID < 2 ? 0.25 : 0.75;
   o = (gl_SampleMaskIn[0] == 3) ? vec4(1.0) : vec4(1.0, 0.0, 0.0, 1.0);
}
