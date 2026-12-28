#include <pch.h>
#include "World/WorldCamera.h"

namespace World
{
	void WorldCamera::Update(const WorldFrame& frame)
	{
		m_longitude = std::remainder(m_longitude, 360.0); m_latitude = std::clamp(m_latitude, -89.5, 89.5);
		m_heading = std::fmod(std::fmod(m_heading, 360.0) + 360.0, 360.0);
		m_tilt = std::clamp(m_tilt, 0.0, 175.0);
		m_eye = frame.ToWorld({ m_longitude, m_latitude, m_height });
		glm::dmat3 axes = frame.GetAxes({ m_longitude, m_latitude, m_height });
		double h = m_heading * Geo::kDegToRad, t = m_tilt * Geo::kDegToRad;
		glm::dvec3 ahead = axes[0] * std::sin(h) + axes[1] * std::cos(h);
		m_worldUp = axes[2];
		m_right   = axes[0] * std::cos(h) - axes[1] * std::sin(h);
		m_forward = ahead * std::sin(t) - m_worldUp * std::cos(t);
		m_up      = ahead * std::cos(t) + m_worldUp * std::sin(t);
	}

	void WorldCamera::SetFromBasis(const WorldFrame& frame, const glm::dvec3& eyeWorld, const glm::dvec3& forwardWorld, const glm::dvec3& upWorld)
	{
		glm::dvec3 position = frame.ToLonLat(eyeWorld);
		if (!std::isfinite(position.x) || !std::isfinite(position.y)) return;
		m_longitude = position.x; m_latitude = position.y; m_height = position.z;
		glm::dmat3 axes = frame.GetAxes(position);
		glm::dvec3 f(glm::dot(forwardWorld, axes[0]), glm::dot(forwardWorld, axes[1]), glm::dot(forwardWorld, axes[2]));
		glm::dvec3 u(glm::dot(upWorld, axes[0]), glm::dot(upWorld, axes[1]), glm::dot(upWorld, axes[2]));
		m_tilt = std::acos(std::clamp(-f.z, -1.0, 1.0)) * Geo::kRadToDeg;
		glm::dvec2 ahead = std::abs(f.z) < 0.999 ? glm::dvec2(f) : glm::dvec2(u) * (f.z < 0.0 ? 1.0 : -1.0); // 바로 아래를 볼 때는 화면 위쪽이 방위
		m_heading = std::atan2(ahead.x, ahead.y) * Geo::kRadToDeg;
		Update(frame);
	}

	glm::dvec3 WorldCamera::GetRay(double ndcX, double ndcY) const
	{
		double tangent = std::tan(m_fovY * 0.5 * Geo::kDegToRad);
		return glm::normalize(m_forward + m_right * (ndcX * tangent * m_aspect) + m_up * (ndcY * tangent));
	}

	void WorldCamera::ZoomTo(const WorldFrame& frame, const glm::dvec3& target, double factor)
	{
		if (frame.m_isGlobe) {
			// 방위와 숙임각은 그대로 두고 높이만 바꾼 뒤, target이 화면의 같은 자리에 오도록 옆으로 옮김
			const glm::dvec3 direction = glm::normalize(target - m_eye), place = frame.ToLonLat(target);
			const glm::dvec3 local(glm::dot(direction, m_right), glm::dot(direction, m_up), glm::dot(direction, m_forward));
			m_height = place.z + (m_height - place.z) * factor;
			Update(frame);
			for (int i = 0; i < 12; i++) {
				glm::dvec3 hit;
				if (!HitSurface(frame, m_eye, m_right * local.x + m_up * local.y + m_forward * local.z, place.z, hit)) break;
				glm::dvec3 now = frame.ToLonLat(hit);
				double east = std::remainder(place.x - now.x, 360.0), north = place.y - now.y;
				m_longitude += east; m_latitude += north;
				Update(frame);
				if (std::abs(east) + std::abs(north) < 1e-10) break;
			}
			return;
		}
		glm::dvec3 position = frame.ToLonLat(target + (m_eye - target) * factor);
		if (!std::isfinite(position.x) || !std::isfinite(position.y)) return;
		m_longitude = position.x; m_latitude = position.y; m_height = position.z;
		Update(frame);
	}

	void WorldCamera::Orbit(const WorldFrame& frame, const glm::dvec3& pivot, double headingDelta, double tiltDelta)
	{
		glm::dvec3 axis = frame.GetUp(frame.ToLonLat(pivot));
		auto rotate = [](const glm::dvec3& v, const glm::dvec3& k, double degrees) {
			double a = degrees * Geo::kDegToRad;
			return v * std::cos(a) + glm::cross(k, v) * std::sin(a) + k * glm::dot(k, v) * (1.0 - std::cos(a));
		};
		glm::dvec3 offset = m_eye - pivot, f = m_forward, u = m_up, r = m_right;
		tiltDelta = std::clamp(m_tilt + tiltDelta, 0.0, 89.0) - m_tilt;
		offset = rotate(offset, r, tiltDelta);  f = rotate(f, r, tiltDelta);  u = rotate(u, r, tiltDelta);
		offset = rotate(offset, axis, -headingDelta); f = rotate(f, axis, -headingDelta); u = rotate(u, axis, -headingDelta);
		SetFromBasis(frame, pivot + offset, f, u);
	}

	void WorldCamera::Move(const WorldFrame& frame, double rightMeters, double forwardMeters, double upMeters)
	{
		double h = m_heading * Geo::kDegToRad;
		double east = rightMeters * std::cos(h) + forwardMeters * std::sin(h), north = -rightMeters * std::sin(h) + forwardMeters * std::cos(h);
		m_latitude += north / 111000.0;
		m_longitude += east / (111320.0 * std::cos(m_latitude * Geo::kDegToRad));
		m_height += upMeters;
		Update(frame);
	}

	bool WorldCamera::HitSurface(const WorldFrame& frame, const glm::dvec3& origin, const glm::dvec3& direction, double surfaceHeight, glm::dvec3& hit)
	{
		if (!frame.m_isGlobe) {
			if (std::abs(direction.z) < 1e-9) return false;
			double t = (surfaceHeight - origin.z) / direction.z;
			hit = origin + direction * t;
			return t > 0.0;
		}
		// 납작한 정도만큼 z를 늘리면 타원체가 구가 된다
		const double a = Geo::kSemiMajor + surfaceHeight, b = Geo::kSemiMajor * (1.0 - Geo::kFlattening) + surfaceHeight;
		glm::dvec3 scale(1.0 / a, 1.0 / a, 1.0 / b), o = origin * scale, d = direction * scale;
		double A = glm::dot(d, d), B = glm::dot(o, d), C = glm::dot(o, o) - 1.0, D = B * B - A * C;
		if (D < 0.0) return false;
		double t = (-B - std::sqrt(D)) / A;
		if (t < 0.0) t = (-B + std::sqrt(D)) / A;
		hit = origin + direction * t;
		return t > 0.0;
	}
}
