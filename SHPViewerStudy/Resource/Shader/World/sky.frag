#include "common.glsl"
#include "light.glsl"
in vec3 v_direction;
out vec4 fragColor;
void main()
{
	vec3 direction = normalize(v_direction);
	float air = airAmount(direction);
	// 우주에서는 공기 띠도 해가 비치는 쪽만 밝음
	vec3 closest = direction * max(dot(u_earthCenter.xyz, direction), 0.0) - u_earthCenter.xyz;
	float day = u_sunColor.w > 0.0 ? mix(1.0, smoothstep(-0.12, 0.15, dot(normalize(closest), u_sunDirection.xyz)), u_sunColor.w) : 1.0;
	vec3 color = mix(vec3(0.004, 0.006, 0.012), mix(skyColor(direction), vec3(0.35, 0.60, 0.95), u_sunColor.w), air * day);
	color += u_sunColor.rgb * smoothstep(0.99985, 0.99995, dot(direction, u_sunDirection.xyz)) * 3.0;
	fragColor = vec4(color, 1.0);
}
