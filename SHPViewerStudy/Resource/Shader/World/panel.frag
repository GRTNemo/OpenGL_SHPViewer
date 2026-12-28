uniform vec4 u_box;         // 상자 크기(픽셀), 맞출 점
uniform vec4 u_color;       // 바탕색
uniform vec4 u_barColor;    // 왼쪽부터 채우는 막대의 색
uniform vec4 u_borderColor; // 테두리 색
uniform vec4 u_shape;       // 막대를 채운 비율, 테두리 두께(픽셀), 모서리 반지름(픽셀), 밝기 배율
in vec2 v_uv;
out vec4 fragColor;

// 모서리가 둥근 상자. 가장자리까지의 거리로 테두리와 투명도를 정함
void main()
{
	vec2 outside = abs((v_uv - 0.5) * u_box.xy) - u_box.xy * 0.5 + u_shape.z;
	float edge = length(max(outside, 0.0)) + min(max(outside.x, outside.y), 0.0) - u_shape.z; // 안쪽이 음수
	vec4 color = v_uv.x < u_shape.x ? u_barColor : u_color;
	float border = u_shape.y > 0.0 ? clamp(edge + u_shape.y + 0.5, 0.0, 1.0) * u_borderColor.a : 0.0; // 바탕 위에 덧칠
	color = vec4(mix(color.rgb, u_borderColor.rgb, border), max(color.a, border));
	color.a *= clamp(0.5 - edge, 0.0, 1.0);
	fragColor = vec4(min(color.rgb * u_shape.w, 1.0) * color.a, color.a);
}
