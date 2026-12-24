// 타일 안 위치(u 동쪽, v 남쪽)를 기준점 9개로 계산
uniform vec3 u_origin;    // 카메라에서 타일 중심까지
uniform vec3 u_points[9];
uniform vec3 u_ups[9];

vec3 weights(float t) { return vec3((2.0 * t - 1.0) * (t - 1.0), 4.0 * t * (1.0 - t), t * (2.0 * t - 1.0)); }

vec3 placeOnTile(vec2 uv, out vec3 up)
{
	vec3 a = weights(uv.x), b = weights(uv.y);
	vec3 position = vec3(0.0);
	up = vec3(0.0);
	for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
		float w = a[i] * b[j];
		position += u_points[j * 3 + i] * w;
		up += u_ups[j * 3 + i] * w;
	}
	up = normalize(up);
	return position + u_origin;
}
