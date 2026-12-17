#version 450
void main()
{
   vec2 p;
   if (gl_VertexIndex == 0)
      p = vec2(0.0, -0.3);
   else if (gl_VertexIndex == 1)
      p = vec2(0.12, -0.3);
   else
      p = vec2(0.0, 0.3);
   float xoff = -0.8 + float(gl_InstanceIndex) * 0.4;
   gl_Position = vec4(p.x + xoff, p.y, 0.0, 1.0);
}
