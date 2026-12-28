#pragma once
#include <cmath>
#include <algorithm>
#include <glm/glm.hpp>

// 좌표 변환 모음 (뷰어와 타일 변환 프로그램이 함께 사용). 경위도는 모두 도 단위
namespace Geo
{
	constexpr double kPi        = 3.14159265358979323846;
	constexpr double kDegToRad  = kPi / 180.0;
	constexpr double kRadToDeg  = 180.0 / kPi;
	constexpr double kSemiMajor = 6378137.0;                 // GRS80 / WGS84 장반경
	constexpr double kFlattening = 1.0 / 298.257222101;      // GRS80 편평률

	// 횡메르카토르 투영 (크뤼거 급수 4차, 중앙 자오선 ±6도 안에서 1mm 미만 오차)
	class TransverseMercator
	{
	public:
		TransverseMercator(double originLongitude, double originLatitude, double scale, double falseEasting, double falseNorthing)
			: m_lon0(originLongitude * kDegToRad), m_scale(scale), m_falseEasting(falseEasting)
		{
			const double n = kFlattening / (2.0 - kFlattening), n2 = n * n, n3 = n2 * n, n4 = n3 * n;
			m_eccentricity = std::sqrt(kFlattening * (2.0 - kFlattening));
			m_radius   = kSemiMajor / (1.0 + n) * (1.0 + n2 / 4.0 + n4 / 64.0);
			m_alpha[0] = n / 2.0 - 2.0 * n2 / 3.0 + 5.0 * n3 / 16.0 + 41.0 * n4 / 180.0;
			m_alpha[1] = 13.0 * n2 / 48.0 - 3.0 * n3 / 5.0 + 557.0 * n4 / 1440.0;
			m_alpha[2] = 61.0 * n3 / 240.0 - 103.0 * n4 / 140.0;
			m_alpha[3] = 49561.0 * n4 / 161280.0;
			m_beta[0]  = n / 2.0 - 2.0 * n2 / 3.0 + 37.0 * n3 / 96.0 - n4 / 360.0;
			m_beta[1]  = n2 / 48.0 + n3 / 15.0 - 437.0 * n4 / 1440.0;
			m_beta[2]  = 17.0 * n3 / 480.0 - 37.0 * n4 / 840.0;
			m_beta[3]  = 4397.0 * n4 / 161280.0;
			m_falseNorthing = 0.0;
			m_falseNorthing = falseNorthing - Forward({ originLongitude, originLatitude }).y;
		}

		// 경위도 -> 평면 좌표(m)
		glm::dvec2 Forward(const glm::dvec2& lonLat) const
		{
			const double sinLat = std::sin(lonLat.y * kDegToRad), dLon = lonLat.x * kDegToRad - m_lon0;
			const double t   = std::sinh(std::atanh(sinLat) - m_eccentricity * std::atanh(m_eccentricity * sinLat));
			const double xi  = std::atan2(t, std::cos(dLon)), eta = std::asinh(std::sin(dLon) / std::hypot(t, std::cos(dLon)));
			double x = eta, y = xi;
			for (int j = 0; j < 4; j++) {
				const double k = 2.0 * (j + 1);
				x += m_alpha[j] * std::cos(k * xi) * std::sinh(k * eta);
				y += m_alpha[j] * std::sin(k * xi) * std::cosh(k * eta);
			}
			return { m_falseEasting + m_scale * m_radius * x, m_falseNorthing + m_scale * m_radius * y };
		}

		// 평면 좌표(m) -> 경위도
		glm::dvec2 Inverse(const glm::dvec2& point) const
		{
			const double xi = (point.y - m_falseNorthing) / (m_scale * m_radius), eta = (point.x - m_falseEasting) / (m_scale * m_radius);
			double xi0 = xi, eta0 = eta;
			for (int j = 0; j < 4; j++) {
				const double k = 2.0 * (j + 1);
				xi0  -= m_beta[j] * std::sin(k * xi) * std::cosh(k * eta);
				eta0 -= m_beta[j] * std::cos(k * xi) * std::sinh(k * eta);
			}
			const double longitude  = m_lon0 + std::atan2(std::sinh(eta0), std::cos(xi0));
			const double tauP = std::sin(xi0) / std::hypot(std::sinh(eta0), std::cos(xi0));
			const double e2   = m_eccentricity * m_eccentricity;
			double tau = tauP / (1.0 - e2);
			for (int i = 0; i < 4; i++) { // 뉴턴법
				const double sigma = std::sinh(m_eccentricity * std::atanh(m_eccentricity * tau / std::hypot(1.0, tau)));
				const double tauI  = tau * std::hypot(1.0, sigma) - sigma * std::hypot(1.0, tau);
				tau += (tauP - tauI) / std::hypot(1.0, tauI) * (1.0 + (1.0 - e2) * tau * tau) / ((1.0 - e2) * std::hypot(1.0, tau));
			}
			return { longitude * kRadToDeg, std::atan(tau) * kRadToDeg };
		}

	private:
		double m_lon0, m_scale, m_falseEasting, m_falseNorthing, m_radius, m_eccentricity;
		double m_alpha[4], m_beta[4];
	};

	inline const TransverseMercator& GetTm5186() { static const TransverseMercator tm(127.0, 38.0, 1.0,    200000.0,  600000.0);  return tm; } // 건물 SHP, 뷰어 평면 좌표
	inline const TransverseMercator& GetTm5179() { static const TransverseMercator tm(127.5, 38.0, 0.9996, 1000000.0, 2000000.0); return tm; } // 등고선 SHP (통합 좌표계)

	// 웹 메르카토르 타일 좌표 (WMTS와 같은 번호, 소수 부분은 타일 안 위치)
	inline glm::dvec2 LonLatToTile(const glm::dvec2& lonLat, int zoom)
	{
		const double count = std::ldexp(1.0, zoom);
		const double latitude   = std::clamp(lonLat.y, -85.05112878, 85.05112878) * kDegToRad;
		return { (lonLat.x + 180.0) / 360.0 * count, (1.0 - std::asinh(std::tan(latitude)) / kPi) * 0.5 * count };
	}
	inline glm::dvec2 TileToLonLat(const glm::dvec2& tile, int zoom)
	{
		const double count = std::ldexp(1.0, zoom);
		return { tile.x / count * 360.0 - 180.0, std::atan(std::sinh(kPi * (1.0 - 2.0 * tile.y / count))) * kRadToDeg };
	}

	// 경위도·높이 -> 지구 중심 좌표(ECEF, m)
	inline glm::dvec3 LonLatToEcef(const glm::dvec3& lonLatHeight)
	{
		const double e2 = kFlattening * (2.0 - kFlattening);
		const double longitude = lonLatHeight.x * kDegToRad, latitude = lonLatHeight.y * kDegToRad, h = lonLatHeight.z;
		const double normal = kSemiMajor / std::sqrt(1.0 - e2 * std::sin(latitude) * std::sin(latitude));
		return { (normal + h) * std::cos(latitude) * std::cos(longitude), (normal + h) * std::cos(latitude) * std::sin(longitude), (normal * (1.0 - e2) + h) * std::sin(latitude) };
	}
	// 지구 중심 좌표 -> 경위도·높이
	inline glm::dvec3 EcefToLonLat(const glm::dvec3& p)
	{
		const double e2 = kFlattening * (2.0 - kFlattening), r = std::hypot(p.x, p.y);
		double latitude = std::atan2(p.z, r * (1.0 - e2)), h = 0.0;
		for (int i = 0; i < 6; i++) {
			const double s = std::sin(latitude), normal = kSemiMajor / std::sqrt(1.0 - e2 * s * s);
			h   = std::abs(latitude) < 1.4 ? r / std::cos(latitude) - normal : p.z / s - normal * (1.0 - e2);
			latitude = std::atan2(p.z, r * (1.0 - e2 * normal / (normal + h)));
		}
		return { std::atan2(p.y, p.x) * kRadToDeg, latitude * kRadToDeg, h };
	}
}
