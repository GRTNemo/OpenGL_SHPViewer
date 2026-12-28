#pragma once
#include "Content/Content.h"

// 키보드로 움직이는 사람. 콘텐츠에서 Start 한 번, Update를 매 프레임 부르면 걷고 뛰고 카메라가 따라간다
//   W A S D·화살표 걷기, Shift 달리기, 스페이스 뛰어오르기, 끌기·Q E 둘러보기, 휠 거리
class Walker
{
public:
	float walkSpeed = 3.0f, runSpeed = 8.0f; // m/s

	bool Start(ContentHost& host, double lon, double lat, double heading); // 물리(GetPhysics().Start)를 시작한 뒤에 부름. 그 자리의 땅을 읽고 땅이나 지붕 위에 세움
	void Update(ContentHost& host, double seconds);
	void Place(ContentHost& host, double lon, double lat);                 // 그 자리의 땅이나 지붕 위로 옮김
	void Wave(double seconds) { m_waveLeft = seconds; }                    // 두 팔을 들어 흔듦
	int32_t Id() const { return m_parts[0]; }                              // 물체 번호. 충돌 알림에서 이 사람을 가리킴
	const CharacterState& State() const { return m_state; }
	bool canMove = true;                                                   // false면 키를 눌러도 움직이지 않음

private:
	glm::dvec3 FindFloor(ContentHost& host, double lon, double lat) const;
	void Pose(ContentHost& host);

	int32_t m_parts[6] = {}; // 몸통, 머리, 왼팔, 오른팔, 왼다리, 오른다리
	CharacterState m_state;
	double m_facing = 0.0;   // 바라보는 방위
	double m_stride = 0.0;   // 걸음 (라디안)
	double m_swing = 0.0;    // 팔다리를 흔드는 크기 0~1
	double m_waveLeft = 0.0;
	double m_airTime = 0.0;
};
