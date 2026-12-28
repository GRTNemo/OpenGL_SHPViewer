#include <pch.h>
#include "Content/Walker.h"

namespace
{
	constexpr float kHeight = 1.75f;
	constexpr double kGroundRadius = 700.0; // 미리 읽어 둘 둘레 (m). 달려서 1분 넘게 걸리는 거리
	struct Part { World::ShapeKind kind; glm::vec3 size; glm::vec4 color; };
	const Part kParts[6] = {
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
	const double ground = host.GetGroundHeight(longitude, latitude), top = ground + 700.0, bottom = ground - 50.0;
	const double hit = host.GetPhysics().Raycast({ longitude, latitude, top }, { longitude, latitude, bottom });
	return { longitude, latitude, (hit < 1.0 ? top + (bottom - top) * hit : ground) + 0.05 };
}

bool Walker::Start(ContentHost& host, double longitude, double latitude, double heading)
{
	host.GetPhysics().AddGround(longitude, latitude, 300.0); // 서 있을 곳만 먼저 읽고 나머지는 걷는 동안 뒤에서 읽음
	for (int32_t i = 0; i < 6; i++) {
		World::Shape shape; shape.kind = kParts[i].kind; shape.size = kParts[i].size; shape.color = kParts[i].color; shape.lonLat = { longitude, latitude, 0.0 };
		m_parts[i] = host.GetItems().Add(shape);
	}
	CharacterInfo info; info.height = kHeight;
	if (!host.GetPhysics().AddCharacter(m_parts[0], FindFloor(host, longitude, latitude), info)) return false;
	m_facing = heading; m_stride = m_swing = m_waveLeft = m_airTime = 0.0;
	m_state = host.GetPhysics().GetCharacter(m_parts[0]);
	ApplyPose(host);
	host.Follow(m_parts[1], 0.1, 7.0, heading, 76.0); // 머리를 따라감
	return true;
}

void Walker::Place(ContentHost& host, double longitude, double latitude)
{
	if (!host.GetPhysics().HasGround(longitude, latitude)) host.GetPhysics().AddGround(longitude, latitude, 100.0);
	host.GetPhysics().PlaceCharacter(m_parts[0], FindFloor(host, longitude, latitude));
}

void Walker::Update(ContentHost& host, double seconds)
{
	Physics& physics = host.GetPhysics();
	m_state = physics.GetCharacter(m_parts[0]);
	const glm::dvec3 feet = m_state.feet;
	physics.ExtendGround(feet.x, feet.y, kGroundRadius);
	if (feet.z < host.GetGroundHeight(feet.x, feet.y) - 20.0) { Place(host, feet.x, feet.y); return; } // 틈으로 빠졌으면 땅 위로

	// 카메라가 보는 쪽이 앞
	glm::dvec2 input = m_canMove ? host.GetMoveInput() : glm::dvec2(0.0), velocity(0.0);
	if (input.x != 0.0 || input.y != 0.0) {
		const double azimuth = host.GetScene().GetCamera().m_heading + std::atan2(input.x, input.y) * Geo::kRadToDeg, speed = host.IsKeyDown(VK_SHIFT) ? m_runSpeed : m_walkSpeed;
		velocity = glm::dvec2(std::sin(azimuth * Geo::kDegToRad), std::cos(azimuth * Geo::kDegToRad)) * speed;
		m_facing += std::remainder(azimuth - m_facing, 360.0) * (1.0 - std::exp(-seconds * 12.0));
		const glm::dvec3 ahead = ContentHost::GetOffset(feet, { velocity * 0.5, 0.0 });
		if (!physics.HasGround(ahead.x, ahead.y)) velocity = glm::dvec2(0.0); // 땅을 아직 읽지 못했으면 기다림
	}
	physics.MoveCharacter(m_parts[0], glm::vec2(velocity));
	if (m_canMove && host.IsKeyDown(VK_SPACE)) physics.Jump(m_parts[0]);

	// 실제로 나아간 속도에 맞춰 걸음을 옮김 (벽에 막히면 제자리)
	const double speed = glm::length(glm::dvec2(m_state.velocity));
	m_airTime = m_state.isOnGround ? 0.0 : m_airTime + seconds;
	m_stride = std::fmod(m_stride + (std::min)(speed * 2.1, 13.0) * seconds, 2.0 * Geo::kPi);
	m_swing += ((std::min)(speed / 5.0, 1.0) - m_swing) * (1.0 - std::exp(-seconds * 10.0));
	m_waveLeft = (std::max)(m_waveLeft - seconds, 0.0);
	ApplyPose(host);
}

void Walker::ApplyPose(ContentHost& host)
{
	// 몸의 앞을 y, 오른쪽을 x로 놓고 만든 뒤 바라보는 쪽으로 돌림
	const glm::dquat turn = glm::angleAxis(-m_facing * Geo::kDegToRad, glm::dvec3(0.0, 0.0, 1.0));
	auto put = [&](int32_t index, const glm::dvec3& pivot, const glm::dvec3& fromPivot, double angle) { // 어깨·골반(pivot)을 중심으로 앞뒤로 돌린 팔다리
		World::Shape* shape = host.GetItems().GetShape(m_parts[index]);
		if (!shape) return;
		const glm::dquat bend = glm::angleAxis(angle, glm::dvec3(1.0, 0.0, 0.0));
		shape->lonLat = ContentHost::GetOffset(m_state.feet, turn * (pivot + bend * fromPivot));
		shape->rotation = glm::quat(turn * bend);
	};
	const double lean = m_swing * 0.10, leg = m_airTime > 0.15 ? 0.5 : std::sin(m_stride) * m_swing * 0.75, bounce = std::abs(std::cos(m_stride)) * m_swing * 0.05;
	double left = -leg * 0.9, right = leg * 0.9;
	if (m_waveLeft > 0.0) { left = 2.7 + 0.3 * std::sin(m_waveLeft * 12.0); right = 2.7 - 0.3 * std::sin(m_waveLeft * 12.0); }
	put(0, { 0.0, 0.0, 0.82 + bounce }, { 0.0, 0.0, 0.31 }, -lean);
	put(1, { 0.0, 0.0, 0.82 + bounce }, { 0.0, 0.0, 0.78 }, -lean);
	put(2, { -0.28, 0.13 * m_swing, 1.42 + bounce }, { 0.0, 0.0, -0.30 }, left);
	put(3, {  0.28, 0.13 * m_swing, 1.42 + bounce }, { 0.0, 0.0, -0.30 }, right);
	put(4, { -0.11, 0.0, 0.82 + bounce }, { 0.0, 0.0, -0.41 }, leg);
	put(5, {  0.11, 0.0, 0.82 + bounce }, { 0.0, 0.0, -0.41 }, -leg);
}
