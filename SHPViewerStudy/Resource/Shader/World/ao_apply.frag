#include "common.glsl"
uniform highp sampler2D u_depth;
uniform sampler2D u_occlusion;
uniform vec4 u_view;
out vec4 fragColor;

// 화면 픽셀에 보이는 점까지의 거리 (m)
float distanceAt(vec2 pixel)
{
	float depth = texelFetch(u_depth, ivec2(clamp(pixel, vec2(0.0), u_view.xy - 1.0)), 0).r;
	vec4 position = u_inverseViewProjection * vec4(pixel / u_view.xy * 2.0 - 1.0, u_view.w > 0.5 ? depth : depth * 2.0 - 1.0, 1.0);
	return length(position.xyz / position.w);
}

// 거리가 비슷한 이웃끼리만 평균 내서 건물 윤곽 밖으로 번지지 않게 함. 3cm쯤의 차이는 비스듬한 땅에서 늘 생기므로 같은 면으로 봄
void main()
{
	vec2 pixel = gl_FragCoord.xy;
	float center = distanceAt(pixel);
	float sum = 0.0, weightSum = 0.0;
	ivec2 base = ivec2(floor(pixel * 0.5 - 0.5)), last = textureSize(u_occlusion, 0) - 1; // 가림 그림은 화면의 절반 크기
	for (int y = -1; y <= 2; y++) {
		for (int x = -1; x <= 2; x++) {
			ivec2 cell = clamp(base + ivec2(x, y), ivec2(0), last);
			float cellWeight = 1.0 / (1e-4 + 0.03 / center + abs(distanceAt(vec2(cell) * 2.0 + 1.5) - center) / center);
			sum += texelFetch(u_occlusion, cell, 0).r * cellWeight;
			weightSum += cellWeight;
		}
	}
	fragColor = vec4(vec3(sum / weightSum), 1.0);
}
