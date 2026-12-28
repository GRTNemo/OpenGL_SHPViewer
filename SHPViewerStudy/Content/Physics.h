#pragma once
#include <memory>
#include <map>
#include "World/Objects.h"

namespace World { class WorldScene; }

// 물리 계산의 정밀도
enum class PhysicsQuality {
	Game,   // 1초에 60번, 땅은 두 칸에 하나
	Precise // 1초에 240번, 땅은 모든 칸, 빠른 물체도 뚫고 지나가지 않게 검사
};

// 움직이는 물체의 성질
struct BodyInfo
{
	float     mass             = 100.0f; // 무게 (kg)
	float     friction         = 0.6f;   // 마찰 계수
	float     bounce           = 0.2f;   // 튀는 정도 (0이면 튀지 않음)
	float     linearDamping    = 0.02f;  // 나아가는 속도가 저절로 느려지는 정도
	float     angularDamping   = 0.05f;  // 도는 속도가 저절로 느려지는 정도
	glm::vec3 velocity{ 0.0f };          // 처음 속도 (동, 북, 위) m/s
	bool      isFixed          = false;  // true면 움직이지 않는 물체
	bool      isSensor         = false;  // true면 부딪히지 않고 들어오고 나가는 것만 알리는 감지 영역 (움직이지 않음). 땅·건물은 감지하지 않음
	bool      isGroundReported = false;  // true면 땅·건물에 닿은 것도 알림
};

// 두 물체가 닿거나 떨어짐. 감지 영역이면 들어오거나 나감
struct ContactEvent
{
	int32_t    first = 0, second = 0; // 물체 번호. 땅·건물은 0
	bool       isBegin = true;        // true면 닿음, false면 떨어짐
	float      speed   = 0.0f;        // 닿을 때 서로 다가오던 속도 (m/s)
	glm::dvec3 lonLat{ 0.0 };         // 닿은 곳 (닿을 때만)

	bool Has(int32_t id) const { return first == id || second == id; }             // 이 물체가 낀 접촉인지
	int32_t GetOther(int32_t id) const { return first == id ? second : first; } // 이 물체와 닿은 상대 물체 번호
};

// 광선이 처음 닿은 곳
struct RayHit
{
	bool       isHit   = false; // 닿은 것이 있는지
	double     ratio   = 1.0;   // 출발점에서 닿은 곳까지의 비율 (0~1). 닿지 않으면 1
	int32_t    shapeId = 0;     // 닿은 물체 번호. 땅·건물은 0
	glm::dvec3 lonLat{ 0.0 };   // 닿은 곳 (닿았을 때만)
};

// 걷는 캐릭터의 성질
struct CharacterInfo
{
	float height     = 1.75f;  // 서 있는 캡슐의 키 (m)
	float radius     = 0.3f;   // 서 있는 캡슐의 반지름 (m)
	float mass       = 70.0f;  // 무게 (kg)
	float pushForce  = 400.0f; // 물체를 미는 힘 (N)
	float maxSlope   = 50.0f;  // 걸어 올라갈 수 있는 비탈 (도)
	float stepHeight = 0.4f;   // 그냥 올라서는 턱 높이 (m)
};

// 걷는 캐릭터의 지금 상태
struct CharacterState
{
	glm::dvec3 feet{ 0.0 };        // 발 위치 (경도, 위도, 해발)
	glm::vec3  velocity{ 0.0f };   // (동, 북, 위) m/s
	bool       isOnGround = false; // 땅이나 물체를 딛고 서 있는지
};

// 지형과 건물에 부딪히는 물리 계산 (Jolt Physics). 시작 지점을 원점으로 하는 (동, 북, 위) 좌표에서 계산하므로 평면과 지구에서 결과가 같다
class Physics
{
public:
	Physics();
	~Physics();

	// 계산 시작. isFineGround: 빠른 계산에서도 땅을 모든 칸으로 만들어 화면의 땅과 맞춤
	void Start(World::WorldScene& scene, double longitude, double latitude, PhysicsQuality quality = PhysicsQuality::Game, bool isFineGround = false);
	void Stop(); // 모든 물체와 땅을 없앰
	bool IsRunning() const { return m_simulation != nullptr; }

	// 이 둘레의 지형과 건물을 부딪히는 면으로 추가. 이미 넣은 타일은 건너뜀. 추가한 삼각형 수를 반환
	int32_t AddGround(double longitude, double latitude, double radius, bool hasBuildings = true);
	// AddGround와 같지만 뒤에서 읽어 화면이 멈추지 않음. 움직이는 물체 둘레를 매 프레임 불러도 됨
	void ExtendGround(double longitude, double latitude, double radius);
	bool HasGround(double longitude, double latitude) const; // 이 지점의 땅이 들어 있는지
	void ReloadBuildings();                                  // 건물 타일이 바뀌었으면 넣어 둔 건물을 뒤에서 다시 읽음

	// GetItems().Add로 만든 물체를 움직이게 함. 부피가 없는 모양이거나 물체가 너무 많으면(땅 포함 8192개) false
	bool AddBody(int32_t shapeId, const World::Shape& shape, const BodyInfo& info);
	void Remove(int32_t shapeId);                                // 물체나 캐릭터를 계산에서만 뺌. GetItems().Remove로 지우면 저절로 빠짐
	void Push(int32_t shapeId, const glm::vec3& velocityChange); // (동, 북, 위) m/s 만큼 속도를 바꿈
	glm::vec3 GetVelocity(int32_t shapeId) const;                // (동, 북, 위) m/s
	bool IsMoving(int32_t shapeId) const;                        // 멈춰서 계산을 쉬고 있으면 false
	void Update(double seconds, World::Objects& objects);        // 계산한 위치를 물체에 반영. 계산 간격 사이의 위치는 앞뒤 결과를 이어서 구함
	std::vector<ContactEvent> TakeContacts();                    // 지난번 이후 닿거나 떨어진 물체들
	// 두 지점 사이에서 처음 막히는 곳. 감지 영역, 캐릭터, ignoredId 물체는 지나감
	RayHit Raycast(const glm::dvec3& from, const glm::dvec3& to, int32_t ignoredId = 0) const;

	// 걷는 캐릭터. 물체 하나(shapeId)의 가운데가 캡슐 가운데를 따라감. 캐릭터끼리는 부딪히지 않음
	bool AddCharacter(int32_t shapeId, const glm::dvec3& feet, const CharacterInfo& info = {});
	void MoveCharacter(int32_t shapeId, const glm::vec2& velocity); // 걸을 속도 (동, 북) m/s. 다시 정할 때까지 유지
	bool Jump(int32_t shapeId, float speed = 4.5f);                 // 땅을 딛고 있을 때만 뛰고 true. 한 번 뛸 때 한 번만 true
	void PlaceCharacter(int32_t shapeId, const glm::dvec3& feet);   // 바로 옮김
	CharacterState GetCharacter(int32_t shapeId) const;             // 화면에 보이는 위치 기준

	double m_lastMilliseconds = 0.0; // 지난 계산에 걸린 시간 (ms)

private:
	struct Simulation;                        // Jolt 자료
	std::unique_ptr<Simulation> m_simulation; // 계산 중인 자료. 시작하지 않았으면 nullptr
};
