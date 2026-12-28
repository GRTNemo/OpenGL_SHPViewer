#include "common.glsl"
#include "patch.glsl"
layout(location = 0) in vec2  a_position; // 타일 안 위치 (-1~1)
layout(location = 1) in vec2  a_heights;  // 절대 높이, 바닥에서 잰 높이 (저장 단위)
layout(location = 2) in vec2  a_normal;   // 벽이 바라보는 동·북 방향, 지붕은 0
layout(location = 3) in vec2  a_along;    // 벽을 따라 잰 거리 (0.1m), 타일 안 건물 번호
layout(location = 4) in vec2  a_kind;     // 건물마다 다른 값, 용도
uniform float u_range;
uniform sampler2D u_styles;               // 건물마다 한 칸: 색, 네 번째 값은 BuildingStyles.h의 kDefault 등
uniform int u_hasStyles;
#ifdef SHADOW
uniform mat4 u_shadowMatrix;
#else
out vec3 v_position;
out vec3 v_normal;
out vec3 v_up;
out vec3 v_wall;          // 벽을 따라 잰 거리, 바닥에서 잰 높이 (지붕은 타일 안 동·북 위치), 지붕 여부
flat out vec2 v_building; // 건물마다 다른 값, 용도
flat out vec4 v_style;
#endif

void main()
{
	vec4 style = vec4(0.0);
	if (u_hasStyles != 0) {
		int index = int(a_along.y);
		style = texelFetch(u_styles, ivec2(index % 256, index / 256), 0);
		if (abs(style.a * 255.0 - 1.0) < 0.5) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; } // 숨긴 건물: 정점을 모두 화면 밖 한 점으로
	}
	vec3 up;
	vec3 position = placeOnTile(vec2(0.5 + a_position.x * u_range, 0.5 - a_position.y * u_range), up);
	position += up * (a_heights.x * 0.05 - 200.0);
#ifdef SHADOW
	gl_Position = u_shadowMatrix * vec4(position, 1.0);
#else
	vec3 east = normalize(u_points[5] - u_points[3]);
	east = normalize(east - up * dot(east, up));
	bool isRoof = a_normal == vec2(0.0);
	v_normal = isRoof ? up : east * a_normal.x + cross(up, east) * a_normal.y;
	v_position = position;
	v_up = up;
	v_wall = isRoof ? vec3(a_position * u_range * length(u_points[5] - u_points[3]), 1.0) : vec3(a_along.x * 0.1, a_heights.y * 0.05, 0.0);
	v_building = vec2(a_kind.x / 256.0, a_kind.y);
	v_style = style;
	gl_Position = u_viewProjection * vec4(position, 1.0);
#endif
}
