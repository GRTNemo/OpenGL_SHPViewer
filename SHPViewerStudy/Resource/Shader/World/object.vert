#include "common.glsl"
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec3 a_axisX; // 물체마다: 회전과 크기, 카메라 기준 위치, 색
layout(location = 3) in vec3 a_axisY;
layout(location = 4) in vec3 a_axisZ;
layout(location = 5) in vec3 a_center;
layout(location = 6) in vec4 a_color;
#ifdef SHADOW
uniform mat4 u_shadowMatrix;
#else
out vec3 v_position;
out vec3 v_normal;
out vec4 v_color;
#endif
void main()
{
	vec3 position = a_center + a_axisX * a_position.x + a_axisY * a_position.y + a_axisZ * a_position.z;
#ifdef SHADOW
	gl_Position = u_shadowMatrix * vec4(position, 1.0);
#else
	v_position = position;
	v_normal = a_axisX * a_normal.x / dot(a_axisX, a_axisX) + a_axisY * a_normal.y / dot(a_axisY, a_axisY) + a_axisZ * a_normal.z / dot(a_axisZ, a_axisZ);
	v_color = a_color;
	gl_Position = u_viewProjection * vec4(position, 1.0);
#endif
}
