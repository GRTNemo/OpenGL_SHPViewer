#include "common.glsl"
uniform highp sampler2D u_depth;
uniform vec4 u_view;    // 화면 크기(xy), 거리 1m에서 1m가 차지하는 픽셀(z), 깊이 범위가 0~1이면 1(w)
uniform float u_radius; // 살펴보는 거리 (m)
uniform float u_range;  // 이 거리까지만 (m)
out vec4 fragColor;

// 화면 픽셀에 보이는 점의 카메라 기준 위치
vec3 positionAt(vec2 pixel)
{
	pixel = clamp(pixel, vec2(0.0), u_view.xy - 1.0); // 화면 밖은 가장자리의 점을 사용
	float depth = texelFetch(u_depth, ivec2(pixel), 0).r;
	vec4 position = u_inverseViewProjection * vec4((floor(pixel) + 0.5) / u_view.xy * 2.0 - 1.0, u_view.w > 0.5 ? depth : depth * 2.0 - 1.0, 1.0);
	return position.xyz / position.w;
}

// 둘레의 점들이 이 점의 면보다 얼마나 솟아 있는지로 구석진 정도를 구함
void main()
{
	vec2 pixel = clamp(floor(gl_FragCoord.xy) * 2.0 + 1.0, vec2(1.0), u_view.xy - 2.0); // 이웃 픽셀이 화면 안에 있게 함
	vec3 position = positionAt(pixel);
	float distance = length(position);
	fragColor = vec4(1.0);
	if (!(distance < u_range)) return;

	// 가까운 쪽 이웃으로 면의 방향을 구해 건물 모서리에서 틀어지지 않게 함
	vec3 east = positionAt(pixel + vec2(1.0, 0.0)) - position, west = position - positionAt(pixel - vec2(1.0, 0.0));
	vec3 north = positionAt(pixel + vec2(0.0, 1.0)) - position, south = position - positionAt(pixel - vec2(0.0, 1.0));
	vec3 normal = normalize(cross(dot(east, east) < dot(west, west) ? east : west, dot(north, north) < dot(south, south) ? north : south));

	float reach = min(u_radius * u_view.z / distance, 90.0); // 살펴보는 거리 (픽셀)
	if (reach < 2.0) return;
	// 가까운 곳은 픽셀 수에 막혀 실제로 살펴보는 거리가 짧음. 그보다 앞에 있는 물체는 이 면을 가리는 것이 아님
	float radius = reach * distance / u_view.z;
	ivec2 cell = ivec2(gl_FragCoord.xy) & 3;
	float turn = float((cell.x * 4 + cell.y * 7 + (cell.x ^ cell.y) * 5) & 15) / 16.0; // 4x4 픽셀마다 다른 방향. 흐리게 할 때 없어짐

	// 나선을 따라 둘레의 점을 살펴봄
	float sum = 0.0;
	const int kSampleCount = 12;
	for (int i = 0; i < kSampleCount; i++) {
		float ratio = (float(i) + 0.5 + turn * 0.5) / float(kSampleCount);
		float angle = 6.2831853 * (ratio * 3.7 + turn);
		vec3 toSample = positionAt(pixel + vec2(cos(angle), sin(angle)) * ratio * reach) - position;
		float squaredDistance = dot(toSample, toSample);
		sum += max(dot(toSample, normal) / sqrt(squaredDistance + 1e-4) - 0.12, 0.0) * max(1.0 - squaredDistance / (radius * radius), 0.0);
	}
	float amount = clamp(sum / float(kSampleCount) * 2.2, 0.0, 0.75);
	amount *= 1.0 - smoothstep(u_range * 0.6, u_range, distance);
	fragColor = vec4(vec3(1.0 - amount), 1.0);
}
