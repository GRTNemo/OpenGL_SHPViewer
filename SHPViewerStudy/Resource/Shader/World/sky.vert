#include "common.glsl"
uniform float u_farDepth;
out vec3 v_direction;

// 화면을 덮는 삼각형의 꼭짓점마다 시선 방향을 구함
void main()
{
	vec2 corner = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
	vec4 position = u_inverseViewProjection * vec4(corner, 0.5, 1.0);
	v_direction = position.xyz / position.w;
	gl_Position = vec4(corner, u_farDepth, 1.0);
}
