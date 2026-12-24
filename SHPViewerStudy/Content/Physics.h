#pragma once
#include <memory>
#include <map>
#include "World/Objects.h"

namespace World { class WorldScene; }

enum class PhysicsQuality { Game, Precise }; // 게임: 1초에 60번, 땅은 두 칸에 하나 / 정밀: 1초에 240번, 땅은 모든 칸, 빠른 물체도 뚫고 지나가지 않게 검사

struct BodyInfo {
	float mass = 100.0f;                   // kg
	float friction = 0.6f, bounce = 0.2f;
	float linearDamping = 0.02f, angularDamping = 0.05f; // 저절로 느려지는 정도
	glm::vec3 velocity{ 0.0f };            // 처음 속도 (동, 북, 위) m/s
	bool isFixed = false;                  // true면 움직이지 않는 물체
};

// 지형과 건물에 부딪히는 물리 계산 (Jolt Physics). 시작 지점을 원점으로 하는 (동, 북, 위) 좌표에서 계산하므로 평면과 지구에서 결과가 같다
class Physics
{
public:
	Physics();
	~Physics();
	void Start(World::WorldScene& scene, double lon, double lat, PhysicsQuality quality = PhysicsQuality::Game);
	void Stop();
	bool IsRunning() const { return m_simulation != nullptr; }
	int32_t AddGround(double lon, double lat, double radius, bool hasBuildings = true); // 이 둘레의 지형과 건물을 부딪히는 면으로 추가. 이미 넣은 타일은 건너뜀. 추가한 삼각형 수
	bool AddBody(int32_t shapeId, const World::Shape& shape, const BodyInfo& info);     // Items().Add로 만든 물체를 움직이게 함. 물체가 너무 많으면(땅 포함 8192개) false
	void Remove(int32_t shapeId);
	void Push(int32_t shapeId, const glm::vec3& velocityChange);                        // (동, 북, 위) m/s 만큼 속도를 바꿈
	glm::vec3 Velocity(int32_t shapeId) const;
	bool IsMoving(int32_t shapeId) const;                                               // 멈춰서 계산을 쉬고 있으면 false
	void Update(double seconds, World::Objects& objects);                               // 계산한 위치를 물체에 반영
	double lastMilliseconds = 0.0;                                                      // 지난 계산에 걸린 시간

private:
	struct Simulation; // Jolt 자료
	std::unique_ptr<Simulation> m_simulation;
};
