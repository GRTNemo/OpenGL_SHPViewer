#include "common.glsl"
uniform vec4 u_position; // w가 1이면 카메라 기준 위치, 0이면 화면 위치(-1~1)
uniform vec4 u_box;      // 그림 크기(픽셀), 맞출 점
uniform vec2 u_viewport;
out vec2 v_uv;

// 사각형 하나를 정점 버퍼 없이 만들어 글자 그림을 놓을 자리에 둠
void main()
{
	int vertexId = gl_VertexID;
	vec2 corner = vec2((vertexId == 1 || vertexId == 2 || vertexId == 4) ? 1.0 : 0.0, (vertexId == 2 || vertexId == 4 || vertexId == 5) ? 1.0 : 0.0);
	vec4 center = u_position.w > 0.5 ? u_viewProjection * vec4(u_position.xyz, 1.0) : vec4(u_position.xy, 0.0, 1.0);
	// 픽셀에 맞춰 글자가 흐려지지 않게
	vec2 pixel = floor((center.xy / center.w * 0.5 + 0.5) * u_viewport - u_box.zw * u_box.xy + 0.5) + corner * u_box.xy;
	v_uv = vec2(corner.x, 1.0 - corner.y);
	gl_Position = vec4(pixel / u_viewport * 2.0 - 1.0, 0.5, 1.0);
}
