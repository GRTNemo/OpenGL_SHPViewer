// 타일 안 위치(u 동쪽, v 남쪽)를 기준점 9개로 계산
uniform vec3 u_origin;    // 카메라에서 타일 중심까지
uniform vec3 u_points[9]; // 타일 중심 기준 기준점 (북서쪽부터)
uniform vec3 u_ups[9];    // 기준점마다 위쪽 방향

// 한 방향의 기준점 3개(0, 0.5, 1)를 섞는 비율
vec3 weights(float ratio) { return vec3((2.0 * ratio - 1.0) * (ratio - 1.0), 4.0 * ratio * (1.0 - ratio), ratio * (2.0 * ratio - 1.0)); }

// 타일 안 위치(0~1)를 카메라 기준 위치로 바꾸고 위쪽 방향도 구함
vec3 placeOnTile(vec2 uv, out vec3 up)
{
	vec3 weightsU = weights(uv.x), weightsV = weights(uv.y);
	vec3 position = vec3(0.0);
	up = vec3(0.0);
	for (int j = 0; j < 3; j++) {
		for (int i = 0; i < 3; i++) {
			float pointWeight = weightsU[i] * weightsV[j];
			position += u_points[j * 3 + i] * pointWeight;
			up += u_ups[j * 3 + i] * pointWeight;
		}
	}
	up = normalize(up);
	return position + u_origin;
}
