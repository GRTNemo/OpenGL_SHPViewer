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
	vec3 p = (u_cascade[cascade] * vec4(offset, 1.0)).xyz;
	if (p.z <= 0.0 || p.z >= 1.0) return 1.0;
	float sum = 0.0, texel = u_cascadeFar.w;
	for (int y = -1; y <= 1; y++) for (int x = -1; x <= 1; x++) sum += texture(u_shadowMap, vec4(p.xy + vec2(x, y) * texel, float(cascade), p.z));
	float fade = smoothstep(u_cascadeFar.z * 0.85, u_cascadeFar.z, distance);
	return mix(sum / 9.0, 1.0, fade);
}

vec3 skyColor(vec3 direction)
{
	float elevation = dot(direction, u_up.xyz);
	float t = pow(clamp(elevation, 0.0, 1.0), 0.45);
	vec3 color = mix(u_fogColor.rgb, u_zenithColor.rgb, t);
	float toSun = max(dot(direction, u_sunDirection.xyz), 0.0);
	return color + u_sunColor.rgb * (0.10 * pow(toSun, 8.0) + 0.25 * pow(toSun, 64.0));
}

vec3 applyFog(vec3 color, vec3 position)
{
	float distance = length(position);
	float amount = 1.0 - exp(-distance * u_fogColor.w);
	return mix(color, skyColor(normalize(position)), amount);
}

vec3 shade(vec3 albedo, vec3 normal, vec3 up, float visibility)
{
	float sun = max(dot(normal, u_sunDirection.xyz), 0.0) * visibility;
	float hemisphere = dot(normal, up) * 0.5 + 0.5;
	return albedo * (u_sunColor.rgb * sun + mix(u_groundLight.rgb, u_skyLight.rgb, hemisphere));
}
