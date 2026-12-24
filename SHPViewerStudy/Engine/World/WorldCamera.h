#pragma once
#include <functional>
#include "World/WorldFrame.h"

namespace World
{
	// 3D 지도 카메라. 위치를 경위도로 가지고 있어 평면과 지구를 바꿔도 같은 곳을 본다
	class WorldCamera
	{
	public:
		double lon = 129.16, lat = 35.155, height = 3000.0; // 카메라 위치
		double heading = 0.0;  // 바라보는 방위 (0 북쪽, 90 동쪽)
		double tilt    = 45.0; // 숙임각 (0 바로 아래, 90 수평)
		double fovY    = 45.0;
		double aspect  = 1.6;

		// 바뀐 위치로 다시 계산되는 값
		glm::dvec3 eye{ 0.0 }, right{ 1, 0, 0 }, up{ 0, 1, 0 }, forward{ 0, 0, -1 }, worldUp{ 0, 0, 1 };

		void Update(const WorldFrame& frame);
		void SetFromBasis(const WorldFrame& frame, const glm::dvec3& eyeWorld, const glm::dvec3& forwardWorld, const glm::dvec3& upWorld); // 월드 방향 -> 경위도·방위·숙임각
		glm::dvec3 Ray(double ndcX, double ndcY) const; // 화면 위치가 가리키는 방향

		void ZoomTo(const WorldFrame& frame, const glm::dvec3& target, double factor);                 // target까지의 거리를 factor배로
		void Orbit(const WorldFrame& frame, const glm::dvec3& pivot, double headingDelta, double tiltDelta); // pivot을 중심으로 회전
		void Move(const WorldFrame& frame, double rightMeters, double forwardMeters, double upMeters); // 지면을 따라 이동
		static bool HitSurface(const WorldFrame& frame, const glm::dvec3& origin, const glm::dvec3& direction, double surfaceHeight, glm::dvec3& hit); // 일정한 높이의 면과 만나는 점

		bool operator==(const WorldCamera& o) const { return lon == o.lon && lat == o.lat && height == o.height && heading == o.heading && tilt == o.tilt && fovY == o.fovY && aspect == o.aspect; }
	};
}
