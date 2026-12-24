#include "common.glsl"
#include "light.glsl"
in vec3 v_position;
in vec3 v_up;
in vec3 v_east;
in vec2 v_heightUv;
in vec2 v_imageUv;
in float v_height;
uniform sampler2D u_normals;
uniform sampler2D u_image;
uniform float u_hasImage;
out vec4 o_color;

void main()
{
	vec3 up = normalize(v_up);
	vec3 east = normalize(v_east - up * dot(v_east, up));
	vec3 north = cross(up, east);
	vec2 tilt = texture(u_normals, v_heightUv).rg * 2.0 - 1.0;
	tilt *= vec2(greaterThan(abs(tilt), vec2(0.006))); // 평지는 정확히 위를 보게
	vec3 normal = normalize(east * tilt.x + north * tilt.y + up * sqrt(max(1.0 - dot(tilt, tilt), 0.0)));

	vec3 albedo = mix(vec3(0.72, 0.74, 0.68), texture(u_image, v_imageUv).rgb, u_hasImage);
	float visibility = sunVisibility(v_position, normal);
	vec3 color = shade(albedo, normal, up, visibility);
	if (abs(v_height) < 0.12) { // 바다: 하늘이 비치고 해 쪽이 반짝임
		vec3 view = normalize(-v_position);
		float day = mix(1.0, smoothstep(-0.12, 0.15, dot(up, u_sunDirection.xyz)), u_sunColor.w);
		float fresnel = 0.02 + 0.6 * pow(1.0 - max(dot(view, up), 0.0), 5.0);
		vec3 reflected = reflect(-view, up);
		color = mix(color, skyColor(reflected) * day, fresnel * (1.0 - 0.7 * u_sunColor.w));
		color += u_sunColor.rgb * pow(max(dot(reflected, u_sunDirection.xyz), 0.0), 180.0) * 0.5 * visibility;
	}
	o_color = vec4(applyFog(color, v_position, up), 1.0);
}
