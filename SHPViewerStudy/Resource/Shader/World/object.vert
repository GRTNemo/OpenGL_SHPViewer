#include "common.glsl"
layout(location = 0) in vec3 inputPosition;
layout(location = 1) in vec3 inputNormal;
layout(location = 2) in vec3 inputAxisX; // 물체마다: 회전과 크기, 카메라 기준 위치, 색
layout(location = 3) in vec3 inputAxisY;
layout(location = 4) in vec3 inputAxisZ;
layout(location = 5) in vec3 inputCenter;
layout(location = 6) in vec4 inputColor;
#ifdef SHADOW
uniform mat4 u_shadowMatrix;
#else
out vec3 v_position;
out vec3 v_normal;
out vec4 v_color;
#endif

// 크기가 1인 도형을 물체의 크기와 방향으로 바꿔 놓음
void main()
{
	vec3 position = inputCenter + inputAxisX * inputPosition.x + inputAxisY * inputPosition.y + inputAxisZ * inputPosition.z;
#ifdef SHADOW
	gl_Position = u_shadowMatrix * vec4(position, 1.0);
#else
	v_position = position;
	v_normal = inputAxisX * inputNormal.x / dot(inputAxisX, inputAxisX) + inputAxisY * inputNormal.y / dot(inputAxisY, inputAxisY)
	         + inputAxisZ * inputNormal.z / dot(inputAxisZ, inputAxisZ);
	v_color = inputColor;
	gl_Position = u_viewProjection * vec4(position, 1.0);
#endif
}
