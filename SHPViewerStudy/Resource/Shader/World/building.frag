#include "common.glsl"
#include "light.glsl"
in vec3 v_position;
in vec3 v_normal;
in vec3 v_up;
in vec3 v_wall;
flat in vec2 v_building;
flat in vec4 v_style;
out vec4 fragColor;

// 위치마다 정해진 0~1의 무작위 값
float hash(vec2 position)
{
	position = fract(position * vec2(123.34, 456.21));
	position += dot(position, position + 45.32);
	return fract(position.x * position.y);
}

// 벽, 지붕, 창문의 색을 정하고 빛을 계산
void main()
{
	vec3 normal = normalize(v_normal), up = normalize(v_up);
	float random = v_building.x;
	float usage  = v_building.y;
	// 용도에 따른 벽 색: 단독주택(01) 따뜻한 색, 공동주택(02) 밝은 색, 공장(17)·창고(18) 회색, 나머지 중간색
	vec3 wall = usage == 1.0 ? mix(vec3(0.93, 0.85, 0.76), vec3(0.84, 0.71, 0.62), random)
	          : usage == 2.0 ? mix(vec3(0.99, 0.98, 0.95), vec3(0.90, 0.91, 0.92), random)
	          : usage == 17.0 || usage == 18.0 ? mix(vec3(0.76, 0.81, 0.86), vec3(0.87, 0.88, 0.88), random)
	          : mix(vec3(0.95, 0.93, 0.89), vec3(0.82, 0.86, 0.91), random);
	vec3 roof = usage == 1.0 ? mix(vec3(0.55, 0.60, 0.55), vec3(0.68, 0.52, 0.45), step(0.6, random))
	          : mix(vec3(0.74, 0.75, 0.74), vec3(0.60, 0.66, 0.62), random);
	vec3 albedo = v_wall.z > 0.5 ? roof : wall;
	vec3 glow = vec3(0.0);

	if (v_style.a > 0.0) { // 색을 정한 건물은 범례와 견줄 수 있게 창문과 용도 색 없이 그림
		albedo = v_style.rgb;
		if (v_style.a < 0.75) { // 빗금: 추정한 값. 멀어서 줄이 안 보이면 평균 색
			float stripe = (v_wall.x + v_wall.y) / 5.0;
			float width  = fwidth(stripe); // 한 픽셀에 들어오는 줄의 수
			float light = 1.0 - smoothstep(0.2 - width, 0.2 + width, abs(fract(stripe) - 0.5));
			albedo = mix(albedo, vec3(0.95), 0.6 * mix(light, 0.4, smoothstep(0.3, 0.8, width)));
		}
	}
	else if (v_wall.z < 0.5) {
		// 창문: 층 높이 3.3m, 간격 약 3m. 멀어서 한 칸이 몇 픽셀 안 되면 평균 밝기로 바뀜
		vec2 cell = vec2(v_wall.x / 3.0, v_wall.y / 3.3);
		vec2 width = fwidth(cell);
		float detail = 1.0 - smoothstep(0.25, 0.6, max(width.x, width.y));
		vec2 inCell = fract(cell); // 칸 안 위치 (0~1)
		vec2 edge   = max(width, vec2(0.02));
		float window = smoothstep(0.22 - edge.x, 0.22 + edge.x, inCell.x) * (1.0 - smoothstep(0.78 - edge.x, 0.78 + edge.x, inCell.x))
		             * smoothstep(0.30 - edge.y, 0.30 + edge.y, inCell.y) * (1.0 - smoothstep(0.75 - edge.y, 0.75 + edge.y, inCell.y));
		window = mix(0.25, window, detail) * step(0.3, v_wall.y);

		// 유리에는 하늘이 비치고, 밤에는 일부 창에 불이 켜짐
		vec3 view = normalize(v_position);
		vec3 glass = mix(vec3(0.34, 0.41, 0.48), skyColor(reflect(view, normal)), 0.40);
		albedo = mix(albedo, glass, window * 0.7);
		float night = 1.0 - u_sunDirection.w;
		float lit = step(0.62, hash(floor(cell) + random * 91.0));
		glow = vec3(1.0, 0.78, 0.45) * window * mix(0.45, lit, detail) * night * 1.2;
		albedo *= 0.78 + 0.22 * smoothstep(0.0, 6.0, v_wall.y); // 바닥 쪽을 조금 어둡게
	}
	vec3 color = shade(albedo, normal, up, sunVisibility(v_position, normal)) + glow;
	fragColor = vec4(applyFog(color, v_position, normalize(v_up)), 1.0);
}
