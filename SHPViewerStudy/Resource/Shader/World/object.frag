#include "common.glsl"
#include "light.glsl"
in vec3 v_position;
in vec3 v_normal;
in vec4 v_color;
out vec4 fragColor;

// 도형의 색에 빛과 안개를 더함
void main()
{
	vec3 normal = normalize(v_normal);
	vec3 color = shade(v_color.rgb, normal, u_up.xyz, sunVisibility(v_position, normal));
	fragColor = vec4(applyFog(color, v_position, u_up.xyz), 1.0);
}
