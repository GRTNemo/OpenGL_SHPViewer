#include <pch.h>
#include "World/WorldCamera.h"

namespace World
{
	void WorldCamera::Update(const WorldFrame& frame)
	{
		lon = std::remainder(lon, 360.0); lat = std::clamp(lat, -89.5, 89.5);
		heading = std::fmod(std::fmod(heading, 360.0) + 360.0, 360.0);
		tilt = std::clamp(tilt, 0.0, 175.0);
		eye = frame.ToWorld({ lon, lat, height });
		glm::dmat3 axes = frame.Axes({ lon, lat, height });
		double h = heading * Geo::kDegToRad, t = tilt * Geo::kDegToRad;
		glm::dvec3 ahead = axes[0] * std::sin(h) + axes[1] * std::cos(h);
		worldUp = axes[2];
		right   = axes[0] * std::cos(h) - axes[1] * std::sin(h);
		forward = ahead * std::sin(t) - worldUp * std::cos(t);
		up      = ahead * std::cos(t) + worldUp * std::sin(t);
	}

	void WorldCamera::SetFromBasis(const WorldFrame& frame, const glm::dvec3& eyeWorld, const glm::dvec3& forwardWorld, const glm::dvec3& upWorld)
	{
		glm::dvec3 position = frame.ToLonLat(eyeWorld);
		if (!std::isfinite(position.x) || !std::isfinite(position.y)) return;
		lon = position.x; lat = position.y; height = position.z;
		glm::dmat3 axes = frame.Axes(position);
		glm::dvec3 f(glm::dot(forwardWorld, axes[0]), glm::dot(forwardWorld, axes[1]), glm::dot(forwardWorld, axes[2]));
		glm::dvec3 u(glm::dot(upWorld, axes[0]), glm::dot(upWorld, axes[1]), glm::dot(upWorld, axes[2]));
		tilt = std::acos(std::clamp(-f.z, -1.0, 1.0)) * Geo::kRadToDeg;
		glm::dvec2 ahead = std::abs(f.z) < 0.999 ? glm::dvec2(f) : glm::dvec2(u) * (f.z < 0.0 ? 1.0 : -1.0); // 바로 아래를 볼 때는 화면 위쪽이 방위
		heading = std::atan2(ahead.x, ahead.y) * Geo::kRadToDeg;
		Update(frame);
	}

	glm::dvec3 WorldCamera::Ray(double ndcX, double ndcY) const
	{
		double tangent = std::tan(fovY * 0.5 * Geo::kDegToRad);
		return glm::normalize(forward + right * (ndcX * tangent * aspect) + up * (ndcY * tangent));
	}

	void WorldCamera::ZoomTo(const WorldFrame& frame, const glm::dvec3& target, double factor)
	{
		if (frame.isGlobe) {
			// 방위와 숙임각은 그대로 두고 높이만 바꾼 뒤, target이 화면의 같은 자리에 오도록 옆으로 옮김
			const glm::dvec3 direction = glm::normalize(target - eye), place = frame.ToLonLat(target);
			const glm::dvec3 local(glm::dot(direction, right), glm::dot(direction, up), glm::dot(direction, forward));
			height = place.z + (height - place.z) * factor;
			Update(frame);
			for (int i = 0; i < 12; i++) {
				glm::dvec3 hit;
				if (!HitSurface(frame, eye, right * local.x + up * local.y + forward * local.z, place.z, hit)) break;
				glm::dvec3 now = frame.ToLonLat(hit);
				double east = std::remainder(place.x - now.x, 360.0), north = place.y - now.y;
				lon += east; lat += north;
				Update(frame);
				if (std::abs(east) + std::abs(north) < 1e-10) break;
			}
			return;
		}
		glm::dvec3 position = frame.ToLonLat(target + (eye - target) * factor);
		if (!std::isfinite(position.x) || !std::isfinite(position.y)) return;
		lon = position.x; lat = position.y; height = position.z;
		Update(frame);
	}

	void WorldCamera::Orbit(const WorldFrame& frame, const glm::dvec3& pivot, double headingDelta, double tiltDelta)
	{
		glm::dvec3 axis = frame.Up(frame.ToLonLat(pivot));
		auto rotate = [](const glm::dvec3& v, const glm::dvec3& k, double degrees) {
			double a = degrees * Geo::kDegToRad;
			return v * std::cos(a) + glm::cross(k, v) * std::sin(a) + k * glm::dot(k, v) * (1.0 - std::cos(a));
		};
		glm::dvec3 offset = eye - pivot, f = forward, u = up, r = right;
		tiltDelta = std::clamp(tilt + tiltDelta, 0.0, 89.0) - tilt;
		offset = rotate(offset, r, tiltDelta);  f = rotate(f, r, tiltDelta);  u = rotate(u, r, tiltDelta);
		offset = rotate(offset, axis, -headingDelta); f = rotate(f, axis, -headingDelta); u = rotate(u, axis, -headingDelta);
		SetFromBasis(frame, pivot + offset, f, u);
	}

	void WorldCamera::Move(const WorldFrame& frame, double rightMeters, double forwardMeters, double upMeters)
	{
		double h = heading * Geo::kDegToRad;
		double east = rightMeters * std::cos(h) + forwardMeters * std::sin(h), north = -rightMeters * std::sin(h) + forwardMeters * std::cos(h);
		lat += north / 111000.0;
		lon += east / (111320.0 * std::cos(lat * Geo::kDegToRad));
		height += upMeters;
		Update(frame);
	}

	bool WorldCamera::HitSurface(const WorldFrame& frame, const glm::dvec3& origin, const glm::dvec3& direction, double surfaceHeight, glm::dvec3& hit)
	{
		if (!frame.isGlobe) {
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
