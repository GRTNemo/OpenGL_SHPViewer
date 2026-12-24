#include "common.glsl"
#include "light.glsl"
in vec3 v_direction;
out vec4 o_color;
void main()
{
	vec3 direction = normalize(v_direction);
	vec3 color = skyColor(direction);
	color += u_sunColor.rgb * smoothstep(0.99985, 0.99995, dot(direction, u_sunDirection.xyz)) * 3.0;
	o_color = vec4(color, 1.0);
}
