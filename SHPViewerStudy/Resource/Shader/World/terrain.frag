#include "common.glsl"
#include "light.glsl"
in vec3 v_position;
in vec3 v_up;
in vec3 v_east;
in vec2 v_heightUv;
in vec2 v_imageUv[4];
in float v_height;
in vec2 v_waveUv;
uniform sampler2D u_normals;
uniform sampler2D u_image0; // 겹쳐 그리는 지도 그림. 아래에 깔리는 것부터이고 색에는 투명도가 미리 곱해져 있음
uniform sampler2D u_image1;
uniform sampler2D u_image2;
uniform sampler2D u_image3;
uniform vec4 u_opacities;   // 그림마다 불투명한 정도
uniform int  u_imageCount;  // 쓰는 그림 수
out vec4 fragColor;

// 물결의 기울기 (동쪽, 북쪽). 화면의 한 점보다 잘게 보이는 물결은 어른거리지 않게 없앰
vec2 waveSlope()
{
	// 줌 15 타일 하나에 들어가는 물결 수(동, 남)와 기울기
	const vec3 waves[7] = vec3[7](vec3(17.0, 9.0, 0.020), vec3(-13.0, 29.0, 0.020), vec3(41.0, 23.0, 0.018), vec3(-37.0, 58.0, 0.016),
		vec3(83.0, -31.0, 0.016), vec3(61.0, 107.0, 0.014), vec3(-149.0, 71.0, 0.012));
	float pixel = max(length(dFdx(v_waveUv)), length(dFdy(v_waveUv))); // 화면 한 점의 크기 (줌 15 타일 단위)
	if (pixel <= 0.0) return vec2(0.0); // 넓은 타일과 극지방은 물결을 그리지 않음
	vec2 slope = vec2(0.0);
	vec2 bend = 0.004 * sin(6.2831853 * (v_waveUv.yx * vec2(5.0, 7.0))); // 줄무늬처럼 곧지 않게
	for (int i = 0; i < 7; i++) {
		float waveCount = length(waves[i].xy);
		slope += waves[i].xy / waveCount * waves[i].z * cos(6.2831853 * dot(waves[i].xy, v_waveUv + bend) + float(i) * 1.7)
		       * (1.0 - smoothstep(0.12, 0.4, pixel * waveCount));
	}
	return vec2(slope.x, -slope.y);
}

// 아래 색 위에 그림 한 장을 겹침
vec3 overlay(vec3 color, vec4 image, float opacity) { return color * (1.0 - image.a * opacity) + image.rgb * opacity; }

// 땅에 지도 그림을 입히고 빛을 계산. 높이가 0m쯤인 곳은 바다로 그림
void main()
{
	vec3 up = normalize(v_up);
	vec3 east = normalize(v_east - up * dot(v_east, up));
	vec3 north = cross(up, east);
	vec2 tilt = texture(u_normals, v_heightUv).rg * 2.0 - 1.0;
	tilt *= vec2(greaterThan(abs(tilt), vec2(0.006))); // 평지는 정확히 위를 보게
	vec3 normal = normalize(east * tilt.x + north * tilt.y + up * sqrt(max(1.0 - dot(tilt, tilt), 0.0)));

	vec3 albedo = vec3(0.72, 0.74, 0.68);
	if (u_imageCount > 0) albedo = overlay(albedo, texture(u_image0, v_imageUv[0]), u_opacities.x);
	if (u_imageCount > 1) albedo = overlay(albedo, texture(u_image1, v_imageUv[1]), u_opacities.y);
	if (u_imageCount > 2) albedo = overlay(albedo, texture(u_image2, v_imageUv[2]), u_opacities.z);
	if (u_imageCount > 3) albedo = overlay(albedo, texture(u_image3, v_imageUv[3]), u_opacities.w);
	float visibility = sunVisibility(v_position, normal);
	vec3 color = shade(albedo, normal, up, visibility);
	if (u_look.x > 0.5 && abs(v_height) < 0.12) { // 바다: 하늘이 비치고 해 쪽이 반짝임
		vec3 view = normalize(-v_position);
		vec2 slope = waveSlope();
		vec3 surface = normalize(up + east * slope.x + north * slope.y);
		float fresnel = 0.02 + 0.6 * pow(1.0 - max(dot(view, surface), 0.0), 5.0);
		vec3 reflected = reflect(-view, surface);
		reflected = normalize(reflected + up * max(0.02 - dot(reflected, up), 0.0)); // 물 아래를 비추지 않게
		color = mix(color, skyColor(reflected) * dayAmount(up), fresnel * (1.0 - 0.7 * u_sunColor.w));
		color += u_sunColor.rgb * pow(max(dot(reflected, u_sunDirection.xyz), 0.0), 180.0) * 0.5 * visibility * u_look.y; // 하늘과 해를 끄면 반짝이지 않음
	}
	fragColor = vec4(applyFog(color, v_position, up), 1.0);
}
