#include "common.glsl"
#include "patch.glsl"
layout(location = 0) in vec3 inputPosition; // 타일 안 위치(-1~1), 높이(m)
uniform float u_range;

// 고른 건물의 외곽선을 타일 곡면 위에 놓음
void main()
{
	vec3 up;
	vec3 position = placeOnTile(vec2(0.5 + inputPosition.x * u_range, 0.5 - inputPosition.y * u_range), up);
	gl_Position = u_viewProjection * vec4((position + up * inputPosition.z) * 0.9995, 1.0); // 벽과 겹치지 않게 카메라 쪽으로 조금 당김
}
