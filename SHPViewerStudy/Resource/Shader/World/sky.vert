#include "common.glsl"
uniform float u_farDepth;
out vec3 v_direction;
void main()
{
	vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
	vec4 a = u_inverseViewProjection * vec4(p, 0.5, 1.0);
	v_direction = a.xyz / a.w;
	gl_Position = vec4(p, u_farDepth, 1.0);
}
