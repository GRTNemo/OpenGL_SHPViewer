#include "common.glsl"
#include "patch.glsl"
layout(location = 0) in vec3 inputGrid;      // 타일 안 위치(0~1), z: 1이면 틈을 가리는 치마
uniform vec4  u_heightRect;               // 높이 타일 안에서 이 타일이 차지하는 위치(xy)와 크기(zw)
uniform vec4  u_imageRect;                // 지도 그림 안에서 이 타일이 차지하는 위치와 크기
uniform vec4  u_waveRect;                 // 물결 무늬 안에서 이 타일의 위치(xy)와 크기(z)
uniform float u_skirt;
uniform float u_heightStep;               // 높이 저장 단위 (m)
uniform highp usampler2D u_heights;
#ifdef SHADOW
uniform mat4 u_shadowMatrix;
#else
out vec3 v_position;
out vec3 v_up;
out vec3 v_east;
out vec2 v_heightUv;
out vec2 v_imageUv;
out float v_height;
out vec2 v_waveUv;
#endif

float cellHeight(ivec2 cell) { return float(texelFetch(u_heights, clamp(cell, ivec2(0), ivec2(64)) + 1, 0).r) * u_heightStep - 200.0; }

float terrainHeight(vec2 uv)
{
	vec2 g = uv * 64.0; ivec2 c = ivec2(floor(g + 1e-4)); vec2 f = clamp(g - vec2(c), 0.0, 1.0);
	float h00 = cellHeight(c);
	if (f.x < 1e-3 && f.y < 1e-3) return h00;
	float h11 = cellHeight(c + 1);
	if (f.x >= f.y) { float h10 = cellHeight(c + ivec2(1, 0)); return h00 + (h10 - h00) * f.x + (h11 - h10) * f.y; }
	float h01 = cellHeight(c + ivec2(0, 1));
	return h00 + (h01 - h00) * f.y + (h11 - h01) * f.x;
}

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
	v_imageUv = u_imageRect.xy + inputGrid.xy * u_imageRect.zw;
	v_height = height;
	v_waveUv = u_waveRect.xy + inputGrid.xy * u_waveRect.z;
	gl_Position = u_viewProjection * vec4(position, 1.0);
#endif
}
