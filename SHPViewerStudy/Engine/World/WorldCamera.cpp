#include <pch.h>
#include "World/WorldCamera.h"

namespace World
{
	// 경위도와 각도를 허용 범위로 맞추고 월드 위치와 방향을 다시 계산
	void WorldCamera::Update(const WorldFrame& frame)
	{
		m_longitude = std::remainder(m_longitude, 360.0);
		m_latitude  = std::clamp(m_latitude, -89.5, 89.5); // 극점에서는 동쪽과 북쪽이 정해지지 않음
		m_heading   = std::fmod(std::fmod(m_heading, 360.0) + 360.0, 360.0);
		m_tilt      = std::clamp(m_tilt, 0.0, 175.0);
		m_eye = frame.ToWorld({ m_longitude, m_latitude, m_height });
		glm::dmat3 axes = frame.GetAxes({ m_longitude, m_latitude, m_height });
		double heading = m_heading * Geo::kDegToRad, tilt = m_tilt * Geo::kDegToRad;
		glm::dvec3 ahead = axes[0] * std::sin(heading) + axes[1] * std::cos(heading); // 땅에 나란한 앞쪽
		m_worldUp = axes[2];
		m_right   = axes[0] * std::cos(heading) - axes[1] * std::sin(heading);
		m_forward = ahead * std::sin(tilt) - m_worldUp * std::cos(tilt);
		m_up      = ahead * std::cos(tilt) + m_worldUp * std::sin(tilt);
	}

	// 월드 좌표의 위치와 방향에서 경위도, 방위, 숙임각을 거꾸로 구함
	void WorldCamera::SetFromBasis(const WorldFrame& frame, const glm::dvec3& eyeWorld, const glm::dvec3& forwardWorld, const glm::dvec3& upWorld)
	{
		glm::dvec3 position = frame.ToLonLat(eyeWorld);
		if (!std::isfinite(position.x) || !std::isfinite(position.y)) return;
		m_longitude = position.x;
		m_latitude  = position.y;
		m_height    = position.z;

		// 그 자리의 (동, 북, 위) 축으로 바꾼 방향
		glm::dmat3 axes = frame.GetAxes(position);
		glm::dvec3 forward(glm::dot(forwardWorld, axes[0]), glm::dot(forwardWorld, axes[1]), glm::dot(forwardWorld, axes[2]));
		glm::dvec3 up(glm::dot(upWorld, axes[0]), glm::dot(upWorld, axes[1]), glm::dot(upWorld, axes[2]));
		m_tilt = std::acos(std::clamp(-forward.z, -1.0, 1.0)) * Geo::kRadToDeg;
		glm::dvec2 ahead = std::abs(forward.z) < 0.999 ? glm::dvec2(forward) : glm::dvec2(up) * (forward.z < 0.0 ? 1.0 : -1.0); // 바로 아래를 볼 때는 화면 위쪽이 방위
		m_heading = std::atan2(ahead.x, ahead.y) * Geo::kRadToDeg;
		Update(frame);
	}

	// 화면 위치(-1 ~ 1)를 지나는 시선의 방향
	glm::dvec3 WorldCamera::GetRay(double ndcX, double ndcY) const
	{
		double tangent = std::tan(m_fovY * 0.5 * Geo::kDegToRad);
		return glm::normalize(m_forward + m_right * (ndcX * tangent * m_aspect) + m_up * (ndcY * tangent));
	}

	// target을 화면의 같은 자리에 둔 채 거리를 factor배로 바꿈
	void WorldCamera::ZoomTo(const WorldFrame& frame, const glm::dvec3& target, double factor)
	{
		if (frame.m_isGlobe) {
			// 방위와 숙임각은 그대로 두고 높이만 바꾼 뒤, target이 화면의 같은 자리에 오도록 옆으로 옮김
			const glm::dvec3 direction    = glm::normalize(target - m_eye);
			const glm::dvec3 targetLonLat = frame.ToLonLat(target);
			const glm::dvec3 local(glm::dot(direction, m_right), glm::dot(direction, m_up), glm::dot(direction, m_forward)); // 화면 기준 방향
			m_height = targetLonLat.z + (m_height - targetLonLat.z) * factor;
			Update(frame);
			for (int i = 0; i < 12; i++) { // 옮기면 방향도 조금 달라지므로 어긋남이 없어질 때까지 되풀이
				glm::dvec3 hit;
				if (!HitSurface(frame, m_eye, m_right * local.x + m_up * local.y + m_forward * local.z, targetLonLat.z, hit)) break;
				glm::dvec3 hitLonLat = frame.ToLonLat(hit);
				double east = std::remainder(targetLonLat.x - hitLonLat.x, 360.0), north = targetLonLat.y - hitLonLat.y;
				m_longitude += east;
				m_latitude  += north;
				Update(frame);
				if (std::abs(east) + std::abs(north) < 1e-10) break;
			}
			return;
		}
		glm::dvec3 position = frame.ToLonLat(target + (m_eye - target) * factor);
		if (!std::isfinite(position.x) || !std::isfinite(position.y)) return;
		m_longitude = position.x;
		m_latitude  = position.y;
		m_height    = position.z;
		Update(frame);
	}

	// pivot을 중심으로 카메라를 돌림. 땅속으로 들어가지 않게 숙임각은 0 ~ 89도
	void WorldCamera::Orbit(const WorldFrame& frame, const glm::dvec3& pivot, double headingDelta, double tiltDelta)
	{
		glm::dvec3 axis = frame.GetUp(frame.ToLonLat(pivot));
		// direction을 around 축으로 돌림 (로드리게스 공식)
		auto rotate = [](const glm::dvec3& direction, const glm::dvec3& around, double degrees) {
			double angle = degrees * Geo::kDegToRad;
			return direction * std::cos(angle) + glm::cross(around, direction) * std::sin(angle)
				+ around * glm::dot(around, direction) * (1.0 - std::cos(angle));
		};
		glm::dvec3 offset = m_eye - pivot, forward = m_forward, up = m_up, right = m_right;
		tiltDelta = std::clamp(m_tilt + tiltDelta, 0.0, 89.0) - m_tilt;

		// 숙임각만큼 화면 오른쪽 축으로 돌림
		offset  = rotate(offset, right, tiltDelta);
		forward = rotate(forward, right, tiltDelta);
		up      = rotate(up, right, tiltDelta);

		// 방위만큼 위쪽 축으로 돌림
		offset  = rotate(offset, axis, -headingDelta);
		forward = rotate(forward, axis, -headingDelta);
		up      = rotate(up, axis, -headingDelta);
		SetFromBasis(frame, pivot + offset, forward, up);
	}

	// 바라보는 방위를 기준으로 지면을 따라 이동 (m)
	void WorldCamera::Move(const WorldFrame& frame, double rightMeters, double forwardMeters, double upMeters)
	{
		double heading = m_heading * Geo::kDegToRad;
		double east  = rightMeters * std::cos(heading) + forwardMeters * std::sin(heading);
		double north = -rightMeters * std::sin(heading) + forwardMeters * std::cos(heading);
		m_latitude  += north / 111000.0; // 위도 1도의 길이 (m)
		m_longitude += east / (111320.0 * std::cos(m_latitude * Geo::kDegToRad)); // 적도에서 경도 1도의 길이 (m)
		m_height += upMeters;
		Update(frame);
	}

	// origin에서 direction으로 나아가 높이가 surfaceHeight인 면과 만나는 점. 앞쪽에 없으면 false
	bool WorldCamera::HitSurface(const WorldFrame& frame, const glm::dvec3& origin, const glm::dvec3& direction, double surfaceHeight, glm::dvec3& hit)
	{
		if (!frame.m_isGlobe) {
			if (std::abs(direction.z) < 1e-9) return false;
			double distance = (surfaceHeight - origin.z) / direction.z;
			hit = origin + direction * distance;
			return distance > 0.0;
		}
		// 납작한 정도만큼 z를 늘리면 타원체가 구가 된다
		const double equatorRadius = Geo::kSemiMajor + surfaceHeight, poleRadius = Geo::kSemiMajor * (1.0 - Geo::kFlattening) + surfaceHeight;
		glm::dvec3 scale(1.0 / equatorRadius, 1.0 / equatorRadius, 1.0 / poleRadius);
		glm::dvec3 scaledOrigin = origin * scale, scaledDirection = direction * scale;

		// 반지름 1인 구와 만나는 거리의 2차 방정식
		double quadratic    = glm::dot(scaledDirection, scaledDirection);
		double halfLinear   = glm::dot(scaledOrigin, scaledDirection);
		double constant     = glm::dot(scaledOrigin, scaledOrigin) - 1.0;
		double discriminant = halfLinear * halfLinear - quadratic * constant;
		if (discriminant < 0.0) return false;
		double distance = (-halfLinear - std::sqrt(discriminant)) / quadratic;
		if (distance < 0.0) distance = (-halfLinear + std::sqrt(discriminant)) / quadratic; // 가까운 점이 뒤에 있으면 먼 점
		hit = origin + direction * distance;
		return distance > 0.0;
	}
}
