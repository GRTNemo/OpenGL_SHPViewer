#include "common.glsl"
#include "patch.glsl"
layout(location = 0) in vec3 inputGrid;      // 타일 안 위치(0~1), z: 1이면 틈을 가리는 치마
uniform vec4  u_heightRect; // 높이 타일 안에서 이 타일이 차지하는 위치(xy)와 크기(zw)
uniform vec4  u_imageRects[4]; // 지도 그림마다 이 타일이 차지하는 위치와 크기. 아래에 깔리는 것부터
uniform vec4  u_waveRect;   // 물결 무늬 안에서 이 타일의 위치(xy)와 크기(z)
uniform float u_skirt;      // 틈을 가리려고 가장자리를 내리는 길이 (m)
uniform float u_heightStep; // 높이 저장 단위 (m)
uniform highp usampler2D u_heights;
#ifdef SHADOW
uniform mat4 u_shadowMatrix;
#else
out vec3 v_position;
out vec3 v_up;
out vec3 v_east;
out vec2 v_heightUv;
out vec2 v_imageUv[4];
out float v_height;
out vec2 v_waveUv;
#endif

// 높이 격자 한 점의 해발(m). 타일 밖은 가장자리 값
float cellHeight(ivec2 cell) { return float(texelFetch(u_heights, clamp(cell, ivec2(0), ivec2(64)) + 1, 0).r) * u_heightStep - 200.0; }

// 높이 타일 안 위치(0~1)의 해발(m). 격자 한 칸을 북서-남동 대각선으로 나눈 삼각형 위의 높이
float terrainHeight(vec2 uv)
{
	vec2 grid = uv * 64.0;
	ivec2 cell = ivec2(floor(grid + 1e-4));
	vec2 inCell = clamp(grid - vec2(cell), 0.0, 1.0);
	float northWest = cellHeight(cell);
	if (inCell.x < 1e-3 && inCell.y < 1e-3) return northWest;
	float southEast = cellHeight(cell + 1);
	if (inCell.x >= inCell.y) {
		float northEast = cellHeight(cell + ivec2(1, 0));
		return northWest + (northEast - northWest) * inCell.x + (southEast - northEast) * inCell.y;
	}
	float southWest = cellHeight(cell + ivec2(0, 1));
	return northWest + (southWest - northWest) * inCell.y + (southEast - southWest) * inCell.x;
}

// 격자를 타일 곡면 위에 놓고 땅 높이만큼 올림
void main()
{
	vec3 up;
	vec3 position = placeOnTile(inputGrid.xy, up);
	vec2 heightUv = u_heightRect.xy + inputGrid.xy * u_heightRect.zw;
	float height = terrainHeight(heightUv);
	position += up * (height - inputGrid.z * u_skirt);
#ifdef SHADOW
	gl_Position = u_shadowMatrix * vec4(position, 1.0);
#else
	v_position = position;
	v_up = up;
	v_east = u_points[5] - u_points[3];
	v_heightUv = (heightUv * 64.0 + 0.5) / 65.0;
	for (int i = 0; i < 4; i++) v_imageUv[i] = u_imageRects[i].xy + inputGrid.xy * u_imageRects[i].zw;
	v_height = height;
	v_waveUv = u_waveRect.xy + inputGrid.xy * u_waveRect.z;
	gl_Position = u_viewProjection * vec4(position, 1.0);
#endif
}
