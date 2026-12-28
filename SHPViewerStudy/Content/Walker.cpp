#include <pch.h>
#include "Content/Walker.h"

namespace
{
	constexpr float  kHeight       = 1.75f; // 키 (m)
	constexpr double kGroundRadius = 700.0; // 미리 읽어 둘 둘레 (m). 달려서 1분 넘게 걸리는 거리

	// 몸의 한 부분
	struct Part
	{
		World::ShapeKind kind; // 모양
		glm::vec3 size;        // 크기 (m)
		glm::vec4 color;       // 색 (RGBA 0~1)
	};
	const Part kParts[6] = { // 몸통, 머리, 왼팔, 오른팔, 왼다리, 오른다리
		{ World::ShapeKind::Box,    { 0.42f, 0.24f, 0.62f }, { 0.16f, 0.42f, 0.78f, 1.0f } },
		{ World::ShapeKind::Sphere, { 0.27f, 0.27f, 0.30f }, { 0.93f, 0.76f, 0.62f, 1.0f } },
		{ World::ShapeKind::Box,    { 0.12f, 0.13f, 0.60f }, { 0.13f, 0.35f, 0.66f, 1.0f } },
		{ World::ShapeKind::Box,    { 0.12f, 0.13f, 0.60f }, { 0.13f, 0.35f, 0.66f, 1.0f } },
		{ World::ShapeKind::Box,    { 0.17f, 0.18f, 0.82f }, { 0.18f, 0.20f, 0.25f, 1.0f } },
		{ World::ShapeKind::Box,    { 0.17f, 0.18f, 0.82f }, { 0.18f, 0.20f, 0.25f, 1.0f } },
	};
}

// 위에서 내려다보아 처음 닿는 곳. 땅이 아직 없으면 지형 높이
glm::dvec3 Walker::FindFloor(ContentHost& host, double longitude, double latitude) const
{
	const double ground   = host.GetGroundHeight(longitude, latitude);
	const double top      = ground + 700.0; // 내려다보기 시작하는 높이
	const double bottom   = ground - 50.0;
	const double hitRatio = host.GetPhysics().Raycast({ longitude, latitude, top }, { longitude, latitude, bottom });
	return { longitude, latitude, (hitRatio < 1.0 ? top + (bottom - top) * hitRatio : ground) + 0.05 };
}

// 사람을 만들어 땅 위에 세우고 카메라가 따라가게 함
bool Walker::Start(ContentHost& host, double longitude, double latitude, double heading)
{
	host.GetPhysics().AddGround(longitude, latitude, 300.0); // 서 있을 곳만 먼저 읽고 나머지는 걷는 동안 뒤에서 읽음

	// 몸의 각 부분을 물체로 추가
	for (int32_t i = 0; i < 6; i++) {
		World::Shape shape;
		shape.kind   = kParts[i].kind;
		shape.size   = kParts[i].size;
		shape.color  = kParts[i].color;
		shape.lonLat = { longitude, latitude, 0.0 };
		m_parts[i] = host.GetItems().Add(shape);
	}

	// 몸통 번호로 캐릭터를 만듦
	CharacterInfo info;
	info.height = kHeight;
	if (!host.GetPhysics().AddCharacter(m_parts[0], FindFloor(host, longitude, latitude), info)) return false;

	m_facing = heading;
	m_stride = m_swing = m_waveLeft = m_airTime = 0.0;
	m_state = host.GetPhysics().GetCharacter(m_parts[0]);
	ApplyPose(host);
	host.Follow(m_parts[1], 0.1, 7.0, heading, 76.0); // 머리를 따라감
	return true;
}

// 그 자리의 땅이나 지붕 위로 옮김. 땅이 없으면 먼저 읽음
void Walker::Place(ContentHost& host, double longitude, double latitude)
{
	if (!host.GetPhysics().HasGround(longitude, latitude)) host.GetPhysics().AddGround(longitude, latitude, 100.0);
	host.GetPhysics().PlaceCharacter(m_parts[0], FindFloor(host, longitude, latitude));
}

// 키 입력대로 걷고 뛰게 하고 걸음새를 맞춤
void Walker::Update(ContentHost& host, double seconds)
{
	Physics& physics = host.GetPhysics();
	m_state = physics.GetCharacter(m_parts[0]);
	const glm::dvec3 feet = m_state.feet;
	physics.ExtendGround(feet.x, feet.y, kGroundRadius);
	if (feet.z < host.GetGroundHeight(feet.x, feet.y) - 20.0) { Place(host, feet.x, feet.y); return; } // 틈으로 빠졌으면 땅 위로

	// 카메라가 보는 쪽이 앞
	glm::dvec2 input = m_canMove ? host.GetMoveInput() : glm::dvec2(0.0); // (오른쪽, 앞)
	glm::dvec2 velocity(0.0);                                             // (동, 북) m/s
	if (input.x != 0.0 || input.y != 0.0) {
		const double azimuth   = host.GetScene().GetCamera().m_heading + std::atan2(input.x, input.y) * Geo::kRadToDeg;
		const double moveSpeed = host.IsKeyDown(VK_SHIFT) ? m_runSpeed : m_walkSpeed;
		velocity = glm::dvec2(std::sin(azimuth * Geo::kDegToRad), std::cos(azimuth * Geo::kDegToRad)) * moveSpeed;
		m_facing += std::remainder(azimuth - m_facing, 360.0) * (1.0 - std::exp(-seconds * 12.0));
		const glm::dvec3 ahead = ContentHost::GetOffset(feet, { velocity * 0.5, 0.0 }); // 0.5초 뒤에 있을 곳
		if (!physics.HasGround(ahead.x, ahead.y)) velocity = glm::dvec2(0.0); // 땅을 아직 읽지 못했으면 기다림
	}
	physics.MoveCharacter(m_parts[0], glm::vec2(velocity));
	if (m_canMove && host.IsKeyDown(VK_SPACE)) physics.Jump(m_parts[0]);

	// 실제로 나아간 속도에 맞춰 걸음을 옮김 (벽에 막히면 제자리)
	const double speed = glm::length(glm::dvec2(m_state.velocity));
	m_airTime  = m_state.isOnGround ? 0.0 : m_airTime + seconds;
	m_stride   = std::fmod(m_stride + (std::min)(speed * 2.1, 13.0) * seconds, 2.0 * Geo::kPi);
	m_swing   += ((std::min)(speed / 5.0, 1.0) - m_swing) * (1.0 - std::exp(-seconds * 10.0));
	m_waveLeft = (std::max)(m_waveLeft - seconds, 0.0);
	ApplyPose(host);
}

// 몸의 각 부분을 지금 자세로 옮김
void Walker::ApplyPose(ContentHost& host)
{
	// 몸의 앞을 y, 오른쪽을 x로 놓고 만든 뒤 바라보는 쪽으로 돌림
	const glm::dquat turn = glm::angleAxis(-m_facing * Geo::kDegToRad, glm::dvec3(0.0, 0.0, 1.0));

	// 어깨·골반(pivot)을 중심으로 앞뒤로 돌린 팔다리
	auto placePart = [&](int32_t index, const glm::dvec3& pivot, const glm::dvec3& fromPivot, double angle) {
		World::Shape* shape = host.GetItems().GetShape(m_parts[index]);
		if (!shape) return;
		const glm::dquat bend = glm::angleAxis(angle, glm::dvec3(1.0, 0.0, 0.0));
		shape->lonLat   = ContentHost::GetOffset(m_state.feet, turn * (pivot + bend * fromPivot));
		shape->rotation = glm::quat(turn * bend);
	};

	// 걸음에 맞춘 각도 (라디안)와 몸이 오르내리는 높이 (m)
	const double leanAngle = m_swing * 0.10;
	const double legAngle  = m_airTime > 0.15 ? 0.5 : std::sin(m_stride) * m_swing * 0.75; // 공중에서는 다리를 벌린 채로 둠
	const double bounce    = std::abs(std::cos(m_stride)) * m_swing * 0.05;
	double leftArmAngle  = -legAngle * 0.9;
	double rightArmAngle = legAngle * 0.9;
	if (m_waveLeft > 0.0) { // 두 팔을 들어 흔듦
		leftArmAngle  = 2.7 + 0.3 * std::sin(m_waveLeft * 12.0);
		rightArmAngle = 2.7 - 0.3 * std::sin(m_waveLeft * 12.0);
	}

	placePart(0, { 0.0, 0.0, 0.82 + bounce }, { 0.0, 0.0, 0.31 }, -leanAngle);
	placePart(1, { 0.0, 0.0, 0.82 + bounce }, { 0.0, 0.0, 0.78 }, -leanAngle);
	placePart(2, { -0.28, 0.13 * m_swing, 1.42 + bounce }, { 0.0, 0.0, -0.30 }, leftArmAngle);
	placePart(3, {  0.28, 0.13 * m_swing, 1.42 + bounce }, { 0.0, 0.0, -0.30 }, rightArmAngle);
	placePart(4, { -0.11, 0.0, 0.82 + bounce }, { 0.0, 0.0, -0.41 }, legAngle);
	placePart(5, {  0.11, 0.0, 0.82 + bounce }, { 0.0, 0.0, -0.41 }, -legAngle);
}
