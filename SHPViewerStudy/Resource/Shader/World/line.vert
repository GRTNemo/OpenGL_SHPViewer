#include "common.glsl"
layout(location = 0) in vec3 inputFrom; // 카메라 기준 위치
layout(location = 1) in vec3 inputTo;
layout(location = 2) in vec4 inputColor;
layout(location = 3) in float inputWidth;
uniform vec2 u_viewport;
out vec4 v_color;

// 선의 한 마디를 화면에서 두께가 일정한 사각형으로 펼침
void main()
{
	// 땅에 묻히지 않게 카메라 쪽으로 조금 당김
	vec4 from = u_viewProjection * vec4(inputFrom * 0.999, 1.0), to = u_viewProjection * vec4(inputTo * 0.999, 1.0);
	const float kNear = 0.05;
	if (from.w < kNear && to.w < kNear) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
	if (from.w < kNear) from = mix(from, to, (kNear - from.w) / (to.w - from.w)); // 카메라 뒤로 넘어간 부분은 잘라냄
	if (to.w < kNear) to = mix(to, from, (kNear - to.w) / (from.w - to.w));
	vec2 along = (to.xy / to.w - from.xy / from.w) * u_viewport;
	along = length(along) > 1e-4 ? normalize(along) : vec2(1.0, 0.0);
	int vertexId = gl_VertexID;
	float end  = (vertexId == 1 || vertexId == 2 || vertexId == 4) ? 1.0 : 0.0;  // 0 시작점, 1 끝점
	float side = (vertexId == 0 || vertexId == 1 || vertexId == 3) ? -1.0 : 1.0; // 선의 어느 쪽 가장자리인지
	vec4 position = end > 0.5 ? to : from;
	position.xy += (vec2(-along.y, along.x) * side + along * (end * 2.0 - 1.0) * 0.5) * inputWidth / u_viewport * position.w;
	v_color = inputColor;
	gl_Position = position;
}
