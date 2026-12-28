uniform sampler2DArrayShadow u_shadowMap;

// 태양이 가려진 정도 (1이면 햇빛을 받음). normal 방향으로 조금 밀어 자기 그림자 얼룩을 막음
float sunVisibility(vec3 position, vec3 normal)
{
	if (u_cascadeTexel.w < 0.5) return 1.0;
	float distance = length(position);
	if (distance > u_cascadeFar.z) return 1.0;
	int cascade = distance < u_cascadeFar.x ? 0 : distance < u_cascadeFar.y ? 1 : 2;
	float slope = 1.0 - clamp(dot(normal, u_sunDirection.xyz), 0.0, 1.0);
	vec3 offset = position + normal * u_cascadeTexel[cascade] * (0.7 + 1.8 * slope);
	vec3 shadowPosition = (u_cascade[cascade] * vec4(offset, 1.0)).xyz;
	if (shadowPosition.z <= 0.0 || shadowPosition.z >= 1.0) return 1.0;

	// 둘레 9칸을 평균 내어 그림자 가장자리를 부드럽게
	float sum = 0.0;
	float texel = u_cascadeFar.w;
	for (int y = -1; y <= 1; y++) {
		for (int x = -1; x <= 1; x++) sum += texture(u_shadowMap, vec4(shadowPosition.xy + vec2(x, y) * texel, float(cascade), shadowPosition.z));
	}
	float fade = smoothstep(u_cascadeFar.z * 0.85, u_cascadeFar.z, distance);
	return mix(sum / 9.0, 1.0, fade);
}

// 우주에서 본 낮과 밤. 위쪽이 up인 곳이 밤이면 0, 낮이면 1. 땅에서 볼 때는 빛 색에 이미 들어 있어 늘 1
float dayAmount(vec3 up) { return mix(1.0, smoothstep(-0.12, 0.15, dot(up, u_sunDirection.xyz)), u_sunColor.w * u_look.z); }

// 지구를 볼 때 시선이 지나는 공기의 두께에 따른 하늘 밝기. 땅에서는 1, 우주에서는 지구 둘레의 얇은 띠만 1에 가까움
float airAmount(vec3 direction)
{
	if (u_earthCenter.w <= 0.0) return 1.0;
	float along = dot(u_earthCenter.xyz, direction); // 지구 중심과 가장 가까워지는 지점까지의 거리
	float altitude = u_zenithColor.w;
	float lowest = altitude; // 시선이 지나는 가장 낮은 높이 (m)
	if (along > 0.0) lowest = max(length(u_earthCenter.xyz - direction * along) - u_earthCenter.w * 0.9983, 0.0);
	float path = along > 0.0 ? 60.0 : 1.0 / (max(dot(direction, u_up.xyz), 0.0) + 0.025); // 옆으로 볼수록 공기를 길게 지남
	return 1.0 - exp(-4.0 * path * exp(-lowest / 8000.0));
}

// 그 방향의 하늘색. 지평선에서 머리 위로 갈수록 바뀌고 해 둘레는 밝음
vec3 skyColor(vec3 direction)
{
	float elevation = dot(direction, u_up.xyz);
	float zenithRatio = pow(clamp(elevation, 0.0, 1.0), 0.45);
	vec3 color = mix(u_fogColor.rgb, u_zenithColor.rgb, zenithRatio);
	float toSun = max(dot(direction, u_sunDirection.xyz), 0.0);
	return color + u_sunColor.rgb * (0.10 * pow(toSun, 8.0) + 0.25 * pow(toSun, 64.0)) * (1.0 - u_sunColor.w) * u_look.y;
}

// 멀수록 하늘색에 섞이게 함
vec3 applyFog(vec3 color, vec3 position, vec3 up)
{
	float distance = length(position);
	float amount = 1.0 - exp(-distance * u_fogColor.w);
	return mix(color, mix(skyColor(normalize(position)), vec3(0.35, 0.60, 0.95), u_sunColor.w) * dayAmount(up), amount);
}

// 햇빛과 하늘빛을 받은 면의 색
vec3 shade(vec3 albedo, vec3 normal, vec3 up, float visibility)
{
	float sun = max(dot(normal, u_sunDirection.xyz), 0.0) * visibility;
	float hemisphere = dot(normal, up) * 0.5 + 0.5;
	return albedo * (u_sunColor.rgb * sun + mix(u_groundLight.rgb, u_skyLight.rgb, hemisphere) * (0.14 + 0.86 * dayAmount(up)));
}
