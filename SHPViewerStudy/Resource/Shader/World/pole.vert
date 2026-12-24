#include "common.glsl"
layout(location = 0) in vec3  a_position; // 극점 기준 위치
layout(location = 1) in float a_height;
layout(location = 2) in vec3  a_up;
layout(location = 3) in vec2  a_image;
uniform vec3 u_origin;                    // 카메라에서 극점까지
out vec3 v_position;
out vec3 v_up;
out vec3 v_east;
out vec2 v_heightUv;
out vec2 v_imageUv;
out float v_height;
out vec2 v_waveUv;
void main()
{
	v_position = a_position + u_origin;
	v_up = a_up;
	v_east = abs(a_up.x) < 0.5 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
	v_heightUv = vec2(0.5);
	v_imageUv = a_image;
	v_height = a_height;
	v_waveUv = vec2(0.0);
	gl_Position = u_viewProjection * vec4(v_position, 1.0);
}
