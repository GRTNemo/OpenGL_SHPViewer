#include "common.glsl"
layout(location = 0) in vec3 inputFrom; // 카메라 기준 위치
layout(location = 1) in vec3 inputTo;
layout(location = 2) in vec4 inputColor;
layout(location = 3) in float inputWidth;
uniform vec2 u_viewport;
out vec4 v_color;
void main()
{
	vec4 a = u_viewProjection * vec4(inputFrom * 0.999, 1.0), b = u_viewProjection * vec4(inputTo * 0.999, 1.0); // 땅에 묻히지 않게 카메라 쪽으로 조금 당김
	const float near = 0.05;
	if (a.w < near && b.w < near) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
	if (a.w < near) a = mix(a, b, (near - a.w) / (b.w - a.w)); // 카메라 뒤로 넘어간 부분은 잘라냄
	if (b.w < near) b = mix(b, a, (near - b.w) / (a.w - b.w));
	vec2 along = (b.xy / b.w - a.xy / a.w) * u_viewport;
	along = length(along) > 1e-4 ? normalize(along) : vec2(1.0, 0.0);
	int i = gl_VertexID;
	float end = (i == 1 || i == 2 || i == 4) ? 1.0 : 0.0, side = (i == 0 || i == 1 || i == 3) ? -1.0 : 1.0;
	vec4 position = end > 0.5 ? b : a;
	position.xy += (vec2(-along.y, along.x) * side + along * (end * 2.0 - 1.0) * 0.5) * inputWidth / u_viewport * position.w;
	v_color = inputColor;
	gl_Position = position;
}
