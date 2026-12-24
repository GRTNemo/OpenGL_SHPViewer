#include "common.glsl"
#include "patch.glsl"
layout(location = 0) in vec3 a_position; // 타일 안 위치(-1~1), 높이(m)
uniform float u_range;
void main()
{
	vec3 up;
	vec3 position = placeOnTile(vec2(0.5 + a_position.x * u_range, 0.5 - a_position.y * u_range), up);
	gl_Position = u_viewProjection * vec4((position + up * a_position.z) * 0.9995, 1.0); // 벽과 겹치지 않게 카메라 쪽으로 조금 당김
}
