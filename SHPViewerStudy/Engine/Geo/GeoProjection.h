#pragma once
#include <cmath>
#include <algorithm>
#include <glm/glm.hpp>

// 좌표 변환 모음 (뷰어와 타일 변환 프로그램이 함께 사용). 경위도는 모두 도 단위
namespace Geo
{
	constexpr double kPi         = 3.14159265358979323846;
	constexpr double kDegToRad   = kPi / 180.0;
	constexpr double kRadToDeg   = 180.0 / kPi;
	constexpr double kSemiMajor  = 6378137.0;           // GRS80 / WGS84 장반경 (m)
	constexpr double kFlattening = 1.0 / 298.257222101; // GRS80 편평률

	// 횡메르카토르 투영 (크뤼거 급수 4차, 중앙 자오선 ±6도 안에서 1mm 미만 오차)
	class TransverseMercator
	{
	public:
		TransverseMercator(double originLongitude, double originLatitude, double scale, double falseEasting, double falseNorthing)
			: m_originLongitude(originLongitude * kDegToRad), m_scale(scale), m_falseEasting(falseEasting)
		{
			// 장반경과 단반경의 차를 합으로 나눈 값과 그 거듭제곱. 급수의 계수를 만드는 데 사용
			const double ratio = kFlattening / (2.0 - kFlattening), ratio2 = ratio * ratio, ratio3 = ratio2 * ratio, ratio4 = ratio3 * ratio;
			m_eccentricity = std::sqrt(kFlattening * (2.0 - kFlattening));
			m_radius       = kSemiMajor / (1.0 + ratio) * (1.0 + ratio2 / 4.0 + ratio4 / 64.0);
			m_alpha[0] = ratio / 2.0 - 2.0 * ratio2 / 3.0 + 5.0 * ratio3 / 16.0 + 41.0 * ratio4 / 180.0;
			m_alpha[1] = 13.0 * ratio2 / 48.0 - 3.0 * ratio3 / 5.0 + 557.0 * ratio4 / 1440.0;
			m_alpha[2] = 61.0 * ratio3 / 240.0 - 103.0 * ratio4 / 140.0;
			m_alpha[3] = 49561.0 * ratio4 / 161280.0;
			m_beta[0]  = ratio / 2.0 - 2.0 * ratio2 / 3.0 + 37.0 * ratio3 / 96.0 - ratio4 / 360.0;
			m_beta[1]  = ratio2 / 48.0 + ratio3 / 15.0 - 437.0 * ratio4 / 1440.0;
			m_beta[2]  = 17.0 * ratio3 / 480.0 - 37.0 * ratio4 / 840.0;
			m_beta[3]  = 4397.0 * ratio4 / 161280.0;

			// 0으로 두고 원점을 변환해 본 값만큼 옮겨 원점의 y가 falseNorthing이 되게 함
			m_falseNorthing = 0.0;
			m_falseNorthing = falseNorthing - Forward({ originLongitude, originLatitude }).y;
		}

		// 경위도 -> 평면 좌표(m)
		glm::dvec2 Forward(const glm::dvec2& lonLat) const
		{
			const double sinLatitude      = std::sin(lonLat.y * kDegToRad);
			const double longitudeDelta   = lonLat.x * kDegToRad - m_originLongitude;
			// 각을 지키는 구로 옮긴 위도의 탄젠트
			const double conformalTangent = std::sinh(std::atanh(sinLatitude) - m_eccentricity * std::atanh(m_eccentricity * sinLatitude));
			const double northAngle       = std::atan2(conformalTangent, std::cos(longitudeDelta));
			const double eastAngle        = std::asinh(std::sin(longitudeDelta) / std::hypot(conformalTangent, std::cos(longitudeDelta)));

			// 구에서 타원체로 바뀌며 생기는 차이를 급수로 더함
			double x = eastAngle, y = northAngle;
			for (int j = 0; j < 4; j++) {
				const double multiple = 2.0 * (j + 1);
				x += m_alpha[j] * std::cos(multiple * northAngle) * std::sinh(multiple * eastAngle);
				y += m_alpha[j] * std::sin(multiple * northAngle) * std::cosh(multiple * eastAngle);
			}
			return { m_falseEasting + m_scale * m_radius * x, m_falseNorthing + m_scale * m_radius * y };
		}

		// 평면 좌표(m) -> 경위도
		glm::dvec2 Inverse(const glm::dvec2& point) const
		{
			const double northAngle = (point.y - m_falseNorthing) / (m_scale * m_radius);
			const double eastAngle  = (point.x - m_falseEasting) / (m_scale * m_radius);

			// Forward에서 더한 차이를 급수로 뺌
			double sphereNorth = northAngle, sphereEast = eastAngle;
			for (int j = 0; j < 4; j++) {
				const double multiple = 2.0 * (j + 1);
				sphereNorth -= m_beta[j] * std::sin(multiple * northAngle) * std::cosh(multiple * eastAngle);
				sphereEast  -= m_beta[j] * std::cos(multiple * northAngle) * std::sinh(multiple * eastAngle);
			}
			const double longitude           = m_originLongitude + std::atan2(std::sinh(sphereEast), std::cos(sphereNorth));
			const double conformalTangent    = std::sin(sphereNorth) / std::hypot(std::sinh(sphereEast), std::cos(sphereNorth));
			const double squaredEccentricity = m_eccentricity * m_eccentricity;

			// 위도의 탄젠트는 식으로 바로 풀 수 없어 뉴턴법으로 좁혀 감
			double tangent = conformalTangent / (1.0 - squaredEccentricity);
			for (int i = 0; i < 4; i++) {
				const double correction     = std::sinh(m_eccentricity * std::atanh(m_eccentricity * tangent / std::hypot(1.0, tangent)));
				const double currentTangent = tangent * std::hypot(1.0, correction) - correction * std::hypot(1.0, tangent);
				tangent += (conformalTangent - currentTangent) / std::hypot(1.0, currentTangent)
					* (1.0 + (1.0 - squaredEccentricity) * tangent * tangent) / ((1.0 - squaredEccentricity) * std::hypot(1.0, tangent));
			}
			return { longitude * kRadToDeg, std::atan(tangent) * kRadToDeg };
		}

	private:
		double m_originLongitude;                // 중앙 자오선 (라디안)
		double m_scale;                          // 중앙 자오선에서의 축척
		double m_falseEasting, m_falseNorthing;  // 좌표가 음수가 되지 않게 더하는 거리 (m)
		double m_radius;                         // 자오선 길이가 같은 구의 반지름 (m)
		double m_eccentricity;                   // 타원체의 이심률
		double m_alpha[4], m_beta[4];            // 급수 계수: 경위도 -> 평면, 평면 -> 경위도
	};

	// 건물 SHP, 뷰어 평면 좌표의 투영
	inline const TransverseMercator& GetTm5186()
	{
		static const TransverseMercator projection(127.0, 38.0, 1.0, 200000.0, 600000.0);
		return projection;
	}
	// 등고선 SHP의 투영 (통합 좌표계)
	inline const TransverseMercator& GetTm5179()
	{
		static const TransverseMercator projection(127.5, 38.0, 0.9996, 1000000.0, 2000000.0);
		return projection;
	}

	// 경위도 -> 웹 메르카토르 타일 좌표 (WMTS와 같은 번호, 소수 부분은 타일 안 위치)
	inline glm::dvec2 LonLatToTile(const glm::dvec2& lonLat, int zoom)
	{
		const double tileCount = std::ldexp(1.0, zoom);
		const double latitude  = std::clamp(lonLat.y, -85.05112878, 85.05112878) * kDegToRad; // 웹 메르카토르가 나타낼 수 있는 위도까지만
		return { (lonLat.x + 180.0) / 360.0 * tileCount, (1.0 - std::asinh(std::tan(latitude)) / kPi) * 0.5 * tileCount };
	}
	// 웹 메르카토르 타일 좌표 -> 경위도
	inline glm::dvec2 TileToLonLat(const glm::dvec2& tile, int zoom)
	{
		const double tileCount = std::ldexp(1.0, zoom);
		return { tile.x / tileCount * 360.0 - 180.0, std::atan(std::sinh(kPi * (1.0 - 2.0 * tile.y / tileCount))) * kRadToDeg };
	}

	// 경위도·높이 -> 지구 중심 좌표(ECEF, m)
	inline glm::dvec3 LonLatToEcef(const glm::dvec3& lonLatHeight)
	{
		const double squaredEccentricity = kFlattening * (2.0 - kFlattening);
		const double longitude    = lonLatHeight.x * kDegToRad, latitude = lonLatHeight.y * kDegToRad, height = lonLatHeight.z;
		const double normalRadius = kSemiMajor / std::sqrt(1.0 - squaredEccentricity * std::sin(latitude) * std::sin(latitude)); // 면에 수직인 선이 자전축과 만나는 곳까지의 거리
		return { (normalRadius + height) * std::cos(latitude) * std::cos(longitude),
			(normalRadius + height) * std::cos(latitude) * std::sin(longitude),
			(normalRadius * (1.0 - squaredEccentricity) + height) * std::sin(latitude) };
	}
	// 지구 중심 좌표 -> 경위도·높이
	inline glm::dvec3 EcefToLonLat(const glm::dvec3& position)
	{
		const double squaredEccentricity = kFlattening * (2.0 - kFlattening);
		const double axisDistance        = std::hypot(position.x, position.y); // 자전축까지의 거리
		double latitude = std::atan2(position.z, axisDistance * (1.0 - squaredEccentricity)), height = 0.0;
		for (int i = 0; i < 6; i++) { // 위도와 높이가 서로 얽혀 있어 번갈아 고쳐 감
			const double sinLatitude  = std::sin(latitude);
			const double normalRadius = kSemiMajor / std::sqrt(1.0 - squaredEccentricity * sinLatitude * sinLatitude);
			// 극 근처는 cos이 0에 가까워 z로 계산
			height   = std::abs(latitude) < 1.4 ? axisDistance / std::cos(latitude) - normalRadius
				: position.z / sinLatitude - normalRadius * (1.0 - squaredEccentricity);
			latitude = std::atan2(position.z, axisDistance * (1.0 - squaredEccentricity * normalRadius / (normalRadius + height)));
		}
		return { std::atan2(position.y, position.x) * kRadToDeg, latitude * kRadToDeg, height };
	}
}
