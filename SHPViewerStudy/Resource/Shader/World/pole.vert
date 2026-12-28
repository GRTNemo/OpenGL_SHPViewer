#include "common.glsl"
layout(location = 0) in vec3  inputPosition; // 극점 기준 위치
layout(location = 1) in float inputHeight;
layout(location = 2) in vec3  inputUp;
layout(location = 3) in vec2  inputImage;
uniform vec3 u_origin; // 카메라에서 극점까지
out vec3 v_position;
out vec3 v_up;
out vec3 v_east;
out vec2 v_heightUv;
out vec2 v_imageUv[4];
out float v_height;
out vec2 v_waveUv;

// 극점 둘레의 땅. terrain.frag로 칠하므로 나머지 값도 채워 줌
void main()
{
	v_position = inputPosition + u_origin;
	v_up = inputUp;
	v_east = abs(inputUp.x) < 0.5 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
	v_heightUv = vec2(0.5); // 기울기 그림의 가운데 한 점만 사용
	for (int i = 0; i < 4; i++) v_imageUv[i] = inputImage;
	v_height = inputHeight;
	v_waveUv = vec2(0.0); // 값이 변하지 않으면 물결을 그리지 않음
	gl_Position = u_viewProjection * vec4(v_position, 1.0);
}
