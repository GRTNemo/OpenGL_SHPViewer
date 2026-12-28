#pragma once
#include <array>
#include <glm/glm.hpp>
#include "Geo/GeoProjection.h"

// 경위도·높이를 화면에 그릴 좌표로 바꾸는 틀. 평면(EPSG:5186)과 지구(ECEF)를 같은 코드로 그리기 위해 사용
namespace World
{
	struct TileKey
	{
		int32_t z = 0, x = 0, y = 0;
		int32_t layer = 0; // 그림 타일에서 지도 종류를 구분 (MapStyle)
		bool operator==(const TileKey& other) const { return z == other.z && x == other.x && y == other.y && layer == other.layer; }
		TileKey GetParent() const { return { z - 1, x >> 1, y >> 1, layer }; }
		TileKey GetChild(int32_t i) const { return { z + 1, x * 2 + (i & 1), y * 2 + (i >> 1), layer }; }
		int64_t GetId() const { return (static_cast<int64_t>(layer) << 58) | (static_cast<int64_t>(z) << 52) | (static_cast<int64_t>(x) << 26) | y; }
	};

	// 휴전선 남쪽의 우리나라 둘레인지. 이 안에서 지형 타일이 없으면 바다이고, 밖에서는 전 세계 타일을 대신 쓴다
	// (Tools/world/make_world_tiles.py의 in_south_korea와 같아야 함)
	inline bool IsSouthKorea(double longitude, double latitude)
	{
		if (longitude < 124.5 || longitude > 132.0 || latitude < 32.9 || latitude > 38.7) return false;
		if (latitude < 34.8 && longitude > 129.0) return false; // 쓰시마와 규슈
		constexpr double line[][2] = { { 124.5, 37.6 }, { 126.1, 37.6 }, { 126.68, 37.95 }, { 127.1, 38.25 }, { 127.8, 38.32 }, { 128.36, 38.62 }, { 132.0, 38.62 } };
		for (int i = 0; i < 6; i++) if (longitude <= line[i + 1][0]) return latitude < line[i][1] + (line[i + 1][1] - line[i][1]) * (longitude - line[i][0]) / (line[i + 1][0] - line[i][0]);
		return false;
	}

	// 타일 하나를 3x3 기준점으로 나타낸 곡면. 타일 안 위치(u 동쪽, v 남쪽, 0~1)를 2차식으로 계산하므로
	// 셰이더에는 기준점만 넘기면 되고, 평면과 지구를 같은 정점 데이터로 그릴 수 있다
	struct TilePatch
	{
		glm::dvec3 origin;                // 타일 중심 (월드 좌표)
		std::array<glm::vec3, 9> points;  // 중심 기준 기준점 (높이 0m)
		std::array<glm::vec3, 9> ups;     // 기준점마다 위쪽 방향
		double meters = 0.0;              // 타일 한 변의 실제 길이

		static void GetWeights(float t, float w[3]) { w[0] = (2.0f * t - 1.0f) * (t - 1.0f); w[1] = 4.0f * t * (1.0f - t); w[2] = t * (2.0f * t - 1.0f); }
		glm::vec3 GetPosition(float u, float v, float height) const
		{
			float wu[3], wv[3]; GetWeights(u, wu); GetWeights(v, wv);
			glm::vec3 position(0.0f), up(0.0f);
			for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) { position += points[j * 3 + i] * (wu[i] * wv[j]); up += ups[j * 3 + i] * (wu[i] * wv[j]); }
			return position + glm::normalize(up) * height;
		}
	};

	class WorldFrame
	{
	public:
		bool m_isGlobe = false;

		glm::dvec3 ToWorld(const glm::dvec3& lonLatHeight) const
		{
			if (m_isGlobe) return Geo::LonLatToEcef(lonLatHeight);
			return glm::dvec3(Geo::GetTm5186().Forward(glm::dvec2(lonLatHeight)), lonLatHeight.z);
		}
		glm::dvec3 ToLonLat(const glm::dvec3& world) const
		{
			if (m_isGlobe) return Geo::EcefToLonLat(world);
			return glm::dvec3(Geo::GetTm5186().Inverse(glm::dvec2(world)), world.z);
		}
		glm::dvec3 GetUp(const glm::dvec3& lonLatHeight) const
		{
			if (!m_isGlobe) return { 0.0, 0.0, 1.0 };
			double longitude = lonLatHeight.x * Geo::kDegToRad, latitude = lonLatHeight.y * Geo::kDegToRad;
			return { std::cos(latitude) * std::cos(longitude), std::cos(latitude) * std::sin(longitude), std::sin(latitude) };
		}
		glm::dmat3 GetAxes(const glm::dvec3& lonLatHeight) const // 열: 동쪽, 북쪽, 위쪽
		{
			if (!m_isGlobe) { // 평면 좌표의 북쪽과 실제 북쪽은 중앙 경선(127도)에서 멀수록 벌어짐 (부산에서 약 1.2도)
				double angle = std::atan(std::tan((lonLatHeight.x - 127.0) * Geo::kDegToRad) * std::sin(lonLatHeight.y * Geo::kDegToRad)), c = std::cos(angle), s = std::sin(angle);
				return glm::dmat3(glm::dvec3(c, s, 0.0), glm::dvec3(-s, c, 0.0), glm::dvec3(0.0, 0.0, 1.0));
			}
			double longitude = lonLatHeight.x * Geo::kDegToRad;
			glm::dvec3 east(-std::sin(longitude), std::cos(longitude), 0.0), up = GetUp(lonLatHeight);
			return glm::dmat3(east, glm::cross(up, east), up);
		}
		TilePatch MakePatch(const TileKey& key) const
		{
			TilePatch patch;
			glm::dvec2 center = Geo::TileToLonLat({ key.x + 0.5, key.y + 0.5 }, key.z);
			patch.origin = ToWorld({ center, 0.0 });
			patch.meters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(center.y * Geo::kDegToRad) / std::ldexp(1.0, key.z);
			for (int j = 0; j < 3; j++) for (int i = 0; i < 3; i++) {
				glm::dvec3 lonLat(Geo::TileToLonLat({ key.x + i * 0.5, key.y + j * 0.5 }, key.z), 0.0);
				patch.points[j * 3 + i] = glm::vec3(ToWorld(lonLat) - patch.origin);
				patch.ups[j * 3 + i]    = glm::vec3(GetUp(lonLat));
			}
			return patch;
		}
	};
}
