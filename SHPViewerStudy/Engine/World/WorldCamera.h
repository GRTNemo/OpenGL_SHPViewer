#pragma once
#include <functional>
#include "World/WorldFrame.h"

namespace World
{
	// 3D 지도 카메라. 위치를 경위도로 가지고 있어 평면과 지구를 바꿔도 같은 곳을 본다
	class WorldCamera
	{
	public:
		double m_longitude = 129.16; // 카메라 위치의 경도 (도)
		double m_latitude  = 35.155; // 카메라 위치의 위도 (도)
		double m_height    = 3000.0; // 카메라 위치의 높이 (m)
		double m_heading   = 0.0;    // 바라보는 방위 (0 북쪽, 90 동쪽)
		double m_tilt      = 45.0;   // 숙임각 (0 바로 아래, 90 수평)
		double m_fovY      = 45.0;   // 위아래 시야각 (도)
		double m_aspect    = 1.6;    // 화면의 가로 / 세로

		// 바뀐 위치로 다시 계산되는 값
		glm::dvec3 m_eye{ 0.0 };             // 월드 좌표의 카메라 위치
		glm::dvec3 m_right{ 1, 0, 0 };       // 화면 오른쪽 방향
		glm::dvec3 m_up{ 0, 1, 0 };          // 화면 위쪽 방향
		glm::dvec3 m_forward{ 0, 0, -1 };    // 바라보는 방향
		glm::dvec3 m_worldUp{ 0, 0, 1 };     // 카메라 자리에서 하늘 쪽

		void Update(const WorldFrame& frame); // 각도를 허용 범위로 맞추고 위의 값을 다시 계산
		// 월드 방향 -> 경위도·방위·숙임각
		void SetFromBasis(const WorldFrame& frame, const glm::dvec3& eyeWorld, const glm::dvec3& forwardWorld, const glm::dvec3& upWorld);
		glm::dvec3 GetRay(double ndcX, double ndcY) const; // 화면 위치(-1 ~ 1)가 가리키는 방향

		void ZoomTo(const WorldFrame& frame, const glm::dvec3& target, double factor); // target까지의 거리를 factor배로
		void Orbit(const WorldFrame& frame, const glm::dvec3& pivot, double headingDelta, double tiltDelta); // pivot을 중심으로 회전
		void Move(const WorldFrame& frame, double rightMeters, double forwardMeters, double upMeters); // 지면을 따라 이동
		// 일정한 높이의 면과 만나는 점
		static bool HitSurface(const WorldFrame& frame, const glm::dvec3& origin, const glm::dvec3& direction, double surfaceHeight, glm::dvec3& hit);

		bool operator==(const WorldCamera& other) const
		{
			return m_longitude == other.m_longitude && m_latitude == other.m_latitude && m_height == other.m_height
				&& m_heading == other.m_heading && m_tilt == other.m_tilt && m_fovY == other.m_fovY && m_aspect == other.m_aspect;
		}
	};
}
