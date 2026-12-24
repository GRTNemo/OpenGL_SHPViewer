#include "common.glsl"
#include "patch.glsl"
layout(location = 0) in vec2  a_position; // 타일 안 위치 (-1~1)
layout(location = 1) in vec2  a_heights;  // 절대 높이, 바닥에서 잰 높이 (저장 단위)
layout(location = 2) in vec4  a_normal;   // xyz 방향, w 건물마다 다른 값
layout(location = 3) in float a_along;    // 벽을 따라 잰 거리 (0.1m)
layout(location = 4) in vec2  a_kind;     // 용도, 지붕 여부
uniform float u_range;
#ifdef SHADOW
uniform mat4 u_shadowMatrix;
#else
out vec3 v_position;
out vec3 v_normal;
out vec3 v_up;
out vec3 v_wall;          // 벽을 따라 잰 거리, 바닥에서 잰 높이, 지붕 여부
flat out vec2 v_building; // 건물마다 다른 값, 용도
#endif

void main()
{
	vec3 up;
	vec3 position = placeOnTile(vec2(0.5 + a_position.x * u_range, 0.5 - a_position.y * u_range), up);
	position += up * (a_heights.x * 0.05 - 200.0);
#ifdef SHADOW
	gl_Position = u_shadowMatrix * vec4(position, 1.0);
#else
	vec3 east = normalize(u_points[5] - u_points[3]);
	east = normalize(east - up * dot(east, up));
	v_normal = east * a_normal.x + cross(up, east) * a_normal.y + up * a_normal.z;
	v_position = position;
	v_up = up;
	v_wall = vec3(a_along * 0.1, a_heights.y * 0.05, a_kind.y);
	v_building = vec2(fract(a_normal.w / 256.0 + 1.0), a_kind.x);
	gl_Position = u_viewProjection * vec4(position, 1.0);
#endif
}
