#pragma once
#include "Content/Content.h"

// 키보드로 움직이는 사람. 콘텐츠에서 Start 한 번, Update를 매 프레임 부르면 걷고 뛰고 카메라가 따라간다
//   W A S D·화살표 걷기, Shift 달리기, 스페이스 뛰어오르기, 끌기·Q E 둘러보기, 휠 거리
class Walker
{
public:
	float m_walkSpeed = 3.0f; // 걷는 속도 (m/s)
	float m_runSpeed  = 8.0f; // 달리는 속도 (m/s)

	// 물리(GetPhysics().Start)를 시작한 뒤에 부름. 그 자리의 땅을 읽고 땅이나 지붕 위에 세움
	bool Start(ContentHost& host, double longitude, double latitude, double heading);
	void Update(ContentHost& host, double seconds);
	void Place(ContentHost& host, double longitude, double latitude); // 그 자리의 땅이나 지붕 위로 옮김
	void Wave(double seconds) { m_waveLeft = seconds; }               // 두 팔을 들어 흔듦
	int32_t GetId() const { return m_parts[0]; }                      // 물체 번호. 충돌 알림에서 이 사람을 가리킴
	const CharacterState& GetState() const { return m_state; }
	bool m_canMove = true;                                            // false면 키를 눌러도 움직이지 않음

private:
	glm::dvec3 FindFloor(ContentHost& host, double longitude, double latitude) const; // 그 자리에서 딛고 설 곳
	void ApplyPose(ContentHost& host);                                                // 몸의 각 부분을 지금 자세로 옮김

	int32_t m_parts[6] = {};  // 물체 번호: 몸통, 머리, 왼팔, 오른팔, 왼다리, 오른다리
	CharacterState m_state;   // 이번 프레임의 위치와 속도
	double m_facing   = 0.0;  // 바라보는 방위 (도)
	double m_stride   = 0.0;  // 걸음 (라디안)
	double m_swing    = 0.0;  // 팔다리를 흔드는 크기 0~1
	double m_waveLeft = 0.0;  // 팔을 흔들 남은 시간 (초)
	double m_airTime  = 0.0;  // 땅에서 떨어져 있던 시간 (초)
};
