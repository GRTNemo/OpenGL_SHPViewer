// 모든 셰이더가 함께 쓰는 값. 순서와 자료형은 WorldScene.h의 구조체와 같아야 함
layout(std140) uniform Frame {
	mat4 u_viewProjection;        // 카메라 기준 위치 -> 화면
	mat4 u_inverseViewProjection; // 화면 -> 카메라 기준 위치
	mat4 u_cascade[3];            // 그림자 단계별 행렬
	vec4 u_cascadeFar;            // 단계별 끝나는 거리, w: 그림자 맵 한 칸 크기(0~1)
	vec4 u_cascadeTexel;          // 단계별 그림자 맵 한 칸의 실제 크기(m), w: 그림자 사용 여부
	vec4 u_sunDirection;          // w: 낮 정도 (0 밤 ~ 1 낮)
	vec4 u_sunColor;              // w: 우주에서 보는 정도 (0 땅 ~ 1 우주)
	vec4 u_skyLight;              // 위를 보는 면이 받는 하늘빛
	vec4 u_groundLight;           // 아래를 보는 면이 받는 땅의 반사광
	vec4 u_fogColor;              // w: 거리당 짙어지는 정도
	vec4 u_zenithColor;           // 머리 위 하늘색, w: 카메라 높이(m)
	vec4 u_up;                    // 카메라 자리에서 위쪽 방향
	vec4 u_earthCenter;           // 지구일 때 지구 중심, w: 반지름 (평면이면 0)
	vec4 u_look;                  // 켠 것은 1: x 물결, y 하늘, z 낮과 밤
};
