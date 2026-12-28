#include <pch.h>
#include <chrono>
#include <future>
#include <mutex>
#include <set>
#pragma warning(push)
#pragma warning(disable: 4100 4127 4244 4267 5045)
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#pragma warning(pop)
#include "Content/Physics.h"
#include "World/WorldScene.h"

namespace
{
	// 물체를 움직이는 것과 고정된 것 두 층으로 나눔. 고정된 것끼리는 부딪히는지 검사하지 않음
	constexpr JPH::ObjectLayer kFixed = 0, kMoving = 1;

	// 층의 수와 이름을 Jolt에 알려 줌
	class LayerNames final : public JPH::BroadPhaseLayerInterface
	{
	public:
		JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
		JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
		{
			return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(layer));
		}
		const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const { return layer == JPH::BroadPhaseLayer(0) ? "fixed" : "moving"; }
	};

	// 물체와 층이 부딪힐 수 있는지. 둘 중 하나는 움직이는 것이어야 함
	class LayerToBroad final : public JPH::ObjectVsBroadPhaseLayerFilter
	{
	public:
		bool ShouldCollide(JPH::ObjectLayer layer, JPH::BroadPhaseLayer broadLayer) const override
		{
			return layer == kMoving || broadLayer == JPH::BroadPhaseLayer(kMoving);
		}
	};

	// 두 물체가 부딪힐 수 있는지. 둘 중 하나는 움직이는 것이어야 함
	class LayerPair final : public JPH::ObjectLayerPairFilter
	{
	public:
		bool ShouldCollide(JPH::ObjectLayer first, JPH::ObjectLayer second) const override { return first == kMoving || second == kMoving; }
	};

	// Jolt를 쓸 준비. 프로그램에서 한 번만
	void PrepareJolt()
	{
		static const bool isReady = [] {
			JPH::RegisterDefaultAllocator();
			JPH::Factory::sInstance = new JPH::Factory();
			JPH::RegisterTypes();
			return true;
		}();
		(void)isReady;
	}

	JPH::Vec3 ToJolt(const glm::vec3& vector) { return { vector.x, vector.y, vector.z }; }
	glm::vec3 ToGlm(const JPH::Vec3& vector) { return { vector.GetX(), vector.GetY(), vector.GetZ() }; }

	// 물체에 붙이는 값: 물체 번호와, 땅에 닿은 것도 알릴지. 땅·건물은 0
	constexpr uint64_t kReportGround = 1ull << 32;
	int32_t GetShapeId(uint64_t userData) { return static_cast<int32_t>(userData & 0xFFFFFFFFull); }

	// Jolt가 알려 주는 접촉은 면 하나하나의 것이라, 두 물체 사이의 접촉 수를 세어 처음 닿을 때와 마지막으로 떨어질 때만 남긴다.
	// 물체끼리의 접촉은 계산 중인 여러 스레드에서 불리므로 목록에 모아 두었다가 메인 스레드에서 꺼낸다
	class Contacts final : public JPH::ContactListener, public JPH::CharacterContactListener
	{
	public:
		// 두 물체가 닿거나 떨어진 일
		struct Event
		{
			int32_t   first, second; // 물체 번호. 작은 것이 first
			bool      isBegin;       // true면 닿음, false면 떨어짐
			float     speed;         // 닿을 때 서로 다가오던 속도 (m/s)
			glm::vec3 place;         // 닿은 곳 (원점 기준 동, 북, 위)
		};

		// 물체끼리 면이 닿음. 계산 스레드에서 불림
		void OnContactAdded(const JPH::Body& firstBody, const JPH::Body& secondBody, const JPH::ContactManifold& manifold, JPH::ContactSettings&) override
		{
			// 땅에 닿은 것은 알리기로 한 물체만 남김
			int32_t first  = GetShapeId(firstBody.GetUserData());
			int32_t second = GetShapeId(secondBody.GetUserData());
			if (!first && !second) return;
			if ((!first && !(secondBody.GetUserData() & kReportGround)) || (!second && !(firstBody.GetUserData() & kReportGround))) return;

			// 닿은 곳에서 면에 수직으로 다가오던 속도
			JPH::RVec3 place = manifold.GetWorldSpaceContactPointOn1(0);
			float speed = (firstBody.GetPointVelocity(place) - secondBody.GetPointVelocity(place)).Dot(manifold.mWorldSpaceNormal);

			std::lock_guard lock(m_mutex);
			const JPH::SubShapeIDPair pair(firstBody.GetID(), manifold.mSubShapeID1, secondBody.GetID(), manifold.mSubShapeID2);
			m_ended.erase(pair); // 잠들었다 깨어나 그대로 닿아 있음
			if (m_touching.emplace(pair, std::make_pair(first, second)).second) Begin(first, second, speed, ToGlm(JPH::Vec3(place)));
		}

		// 물체끼리 면이 떨어짐. 잠들어서 끝난 것일 수 있으므로 표시만 하고 Settle에서 확인
		void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
		{
			std::lock_guard lock(m_mutex);
			if (m_touching.count(pair)) m_ended.insert(pair);
		}

		// 계산 한 번이 끝날 때마다 부름. Jolt는 물체가 멈춰 잠들 때도 접촉이 끝났다고 알리므로,
		// 둘 다 잠든 동안은 닿은 것으로 두고 깨어난 뒤에도 접촉이 없을 때 떨어진 것으로 봄
		void Settle()
		{
			std::lock_guard lock(m_mutex);
			for (auto it = m_ended.begin(); it != m_ended.end();) {
				const JPH::BodyID first  = it->GetBody1ID();
				const JPH::BodyID second = it->GetBody2ID();
				if (m_bodyInterface->IsAdded(first) && m_bodyInterface->IsAdded(second) &&
					!m_bodyInterface->IsActive(first) && !m_bodyInterface->IsActive(second)) {
					++it;
					continue;
				}
				auto found = m_touching.find(*it);
				if (found != m_touching.end()) {
					End(found->second.first, found->second.second);
					m_touching.erase(found);
				}
				it = m_ended.erase(it);
			}
		}

		// 물체나 캐릭터를 없앨 때 닿아 있던 것을 모두 끝냄. Jolt는 캐릭터면 알리지 않고, 물체면 다음 계산 때에야 알림
		void Forget(int32_t shapeId)
		{
			std::lock_guard lock(m_mutex);
			for (auto it = m_walking.begin(); it != m_walking.end();) {
				const int32_t characterId = std::get<0>(it->first);
				if (characterId != shapeId && it->second != shapeId) { ++it; continue; }
				End(characterId, it->second);
				it = m_walking.erase(it);
			}
			for (auto it = m_touching.begin(); it != m_touching.end();) {
				const auto [first, second] = it->second;
				if (first != shapeId && second != shapeId) { ++it; continue; }
				End(first, second);
				m_ended.erase(it->first);
				it = m_touching.erase(it);
			}
		}

		// 캐릭터가 물체에 닿음. 땅·건물에 닿은 것은 알리지 않음
		void OnContactAdded(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& subShape,
			JPH::RVec3Arg place, JPH::Vec3Arg normal, JPH::CharacterContactSettings&) override
		{
			int32_t first  = GetShapeId(character->GetUserData());
			int32_t second = GetShapeId(m_bodyInterface->GetUserData(body));
			if (!second) return;
			float speed = std::abs((character->GetLinearVelocity() - m_bodyInterface->GetPointVelocity(body, place)).Dot(normal));
			std::lock_guard lock(m_mutex);
			if (m_walking.emplace(GetWalkKey(first, body, subShape), second).second) Begin(first, second, speed, ToGlm(JPH::Vec3(place)));
		}

		// 캐릭터가 물체에서 떨어짐
		void OnContactRemoved(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& subShape) override
		{
			int32_t first = GetShapeId(character->GetUserData());
			std::lock_guard lock(m_mutex);
			auto found = m_walking.find(GetWalkKey(first, body, subShape));
			if (found == m_walking.end()) return;
			End(first, found->second);
			m_walking.erase(found);
		}

		// 모아 둔 일을 꺼내고 목록을 비움
		std::vector<Event> Take()
		{
			std::lock_guard lock(m_mutex);
			return std::exchange(m_events, {});
		}

		JPH::BodyInterface* m_bodyInterface = nullptr; // 물체의 상태를 묻는 곳

	private:
		using WalkId = std::tuple<int32_t, uint32_t, uint32_t>; // 캐릭터 번호, Jolt 물체 번호, 물체 안의 면 번호

		// 캐릭터와 닿은 면 하나를 가리키는 값
		static WalkId GetWalkKey(int32_t characterId, const JPH::BodyID& body, const JPH::SubShapeID& subShape)
		{
			return { characterId, body.GetIndexAndSequenceNumber(), subShape.GetValue() };
		}

		// 닿은 면을 하나 늘리고, 첫 면이면 닿은 일로 남김
		void Begin(int32_t first, int32_t second, float speed, const glm::vec3& place)
		{
			if (first > second) std::swap(first, second);
			if (m_counts[{ first, second }]++ == 0) m_events.push_back({ first, second, true, std::abs(speed), place });
		}

		// 닿은 면을 하나 줄이고, 마지막 면이면 떨어진 일로 남김
		void End(int32_t first, int32_t second)
		{
			if (first > second) std::swap(first, second);
			auto count = m_counts.find({ first, second });
			if (count == m_counts.end() || --count->second > 0) return;
			m_counts.erase(count);
			m_events.push_back({ first, second, false, 0.0f, glm::vec3(0.0f) });
		}

		std::mutex m_mutex;                                                    // 아래 목록들을 지킴
		std::map<JPH::SubShapeIDPair, std::pair<int32_t, int32_t>> m_touching; // 닿아 있는 두 면 -> 두 물체 번호
		std::set<JPH::SubShapeIDPair> m_ended;                                 // 끝났다고 알려 왔지만 아직 확인하지 않았거나, 둘 다 잠들어 있는 접촉
		std::map<WalkId, int32_t> m_walking;                                   // 캐릭터가 닿아 있는 면 -> 물체 번호
		std::map<std::pair<int32_t, int32_t>, int32_t> m_counts;               // 두 물체 -> 닿은 면의 수
		std::vector<Event> m_events;                                           // 아직 꺼내 가지 않은 일
	};

	// 광선이 감지 영역, 정해 준 물체 하나, 화면에서 막 지워 다음 Update에서 빠질 물체를 지나가게 함
	struct RayFilter final : JPH::BodyFilter
	{
		RayFilter(const World::Objects& items, int32_t ignoredId) : m_items(items), m_ignoredId(ignoredId) {}
		bool ShouldCollideLocked(const JPH::Body& body) const override
		{
			const int32_t shapeId = GetShapeId(body.GetUserData());
			return !body.IsSensor() && (shapeId == 0 || (shapeId != m_ignoredId && m_items.HasShape(shapeId)));
		}
		const World::Objects& m_items; // 화면에 있는 물체들
		int32_t m_ignoredId;           // 지나갈 물체 번호. 0이면 없음
	};

	// 점들을 감싸는 볼록한 충돌 모양. 부피가 없으면 nullptr
	JPH::ShapeRefC MakeHull(const JPH::Array<JPH::Vec3>& points)
	{
		JPH::Shape::ShapeResult result = JPH::ConvexHullShapeSettings(points, 0.01f).Create();
		return result.HasError() ? nullptr : result.Get();
	}

	// 화면의 도형과 같은 충돌 모양. 가운데가 원점이고 위가 Z축. 부피가 없으면 nullptr
	JPH::ShapeRefC MakeBodyShape(const World::Shape& shape)
	{
		constexpr int32_t kSides = 16; // 둥근 면을 나누는 수
		const glm::vec3 halfSize = shape.size * 0.5f;
		const float smallest = (std::min)({ halfSize.x, halfSize.y, halfSize.z });
		if (smallest <= 0.0f) return nullptr;
		const bool isRound = std::abs(halfSize.x - halfSize.y) < halfSize.x * 0.001f; // 위에서 볼 때 원인지

		// 높이가 z(-1~1)이고 반지름이 radius(0~1)인 둘레의 점들
		JPH::Array<JPH::Vec3> points;
		auto addRing = [&](float z, float radius) {
			for (int32_t i = 0; i < kSides; i++) {
				const float angle = static_cast<float>(2.0 * Geo::kPi) * i / kSides;
				points.push_back(ToJolt(halfSize * glm::vec3(std::cos(angle) * radius, std::sin(angle) * radius, z)));
			}
		};

		switch (shape.kind) {
		case World::ShapeKind::Sphere:
			if (isRound && std::abs(halfSize.x - halfSize.z) < halfSize.x * 0.001f) return new JPH::SphereShape(halfSize.x);
			for (int32_t i = 1; i < kSides / 2; i++) { // 찌그러진 공
				const float angle = static_cast<float>(Geo::kPi) * i / (kSides / 2);
				addRing(std::cos(angle), std::sin(angle));
			}
			points.push_back({ 0.0f, 0.0f, halfSize.z });
			points.push_back({ 0.0f, 0.0f, -halfSize.z });
			return MakeHull(points);
		case World::ShapeKind::Cylinder:
			if (isRound) { // Jolt의 원기둥은 Y축으로 서 있음
				return new JPH::RotatedTranslatedShape(JPH::Vec3::sZero(), JPH::Quat::sRotation(JPH::Vec3::sAxisX(), JPH::JPH_PI * 0.5f),
					new JPH::CylinderShape(halfSize.z, halfSize.x, (std::min)(0.05f, smallest * 0.5f)));
			}
			addRing(1.0f, 1.0f);
			addRing(-1.0f, 1.0f);
			return MakeHull(points);
		case World::ShapeKind::Cone:
			addRing(-1.0f, 1.0f);
			points.push_back({ 0.0f, 0.0f, halfSize.z });
			return MakeHull(points);
		default:
			return new JPH::BoxShape(ToJolt(halfSize), (std::min)(0.05f, smallest * 0.5f));
		}
	}
}

// Jolt 자료와 계산 중인 물체들
struct Physics::Simulation
{
	LayerNames   layers;       // 층 이름
	LayerToBroad layerToBroad; // 물체와 층의 충돌 여부
	LayerPair    layerPair;    // 물체끼리의 충돌 여부
	JPH::TempAllocatorImpl memory{ 32 * 1024 * 1024 }; // 계산하는 동안 쓰는 임시 메모리 (32MB)
	JPH::JobSystemThreadPool jobs{ JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers,
		static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 2u, 8u)) - 1 }; // 계산 스레드 1~7개
	Contacts contacts; // system보다 먼저 만들고 나중에 없앰
	JPH::PhysicsSystem system;                      // Jolt의 물리 세계
	PhysicsQuality quality = PhysicsQuality::Game;  // 계산 정밀도
	bool   isFineGround    = false;                 // 빠른 계산에서도 땅을 모든 칸으로 만들지
	double step            = 1.0 / 60.0;            // 계산 간격 (초)
	double remaining       = 0.0;                   // 아직 계산하지 않은 시간 (초)

	// 원점: 시작 지점의 해발 0m, 축: 그 자리의 동·북·위
	World::WorldFrame globe;  // 경위도와 지구 중심 좌표를 바꾸는 틀
	glm::dvec3 origin{ 0.0 }; // 원점의 지구 중심 좌표 (m)
	glm::dmat3 axes{ 1.0 };   // 동·북·위 축
	glm::vec3 ToLocal(const glm::dvec3& ecef) const { return glm::vec3(glm::transpose(axes) * (ecef - origin)); }
	glm::vec3 FromLonLat(const glm::dvec3& lonLat) const { return ToLocal(globe.ToWorld(lonLat)); }
	glm::dvec3 ToLonLat(const glm::vec3& local) const { return globe.ToLonLat(origin + axes * glm::dvec3(local)); }

	std::string tileFile;            // 우리나라 타일 파일
	std::string worldFile;           // 전 세계 타일 파일. 없으면 빈 글
	bool isFlat = false;             // 땅의 높낮이를 없앤 채로 계산할지
	std::set<int64_t> groundTiles;   // 이미 넣은 땅 타일 (읽는 중인 것도 들어 있음)

	// 타일 하나의 건물들
	struct BuildingGround
	{
		World::TileKey key;          // 타일 번호
		JPH::BodyID    body;         // Jolt 물체 번호. 건물이 없거나 읽는 중이면 잘못된 번호
		std::vector<uint64_t> ids;   // 이 타일에 든 건물 번호. 숨긴 것도 들어 있음
	};
	std::map<int64_t, BuildingGround> buildingTiles; // 타일 -> 이미 넣은 건물 (읽는 중인 것도 들어 있음)
	const World::BuildingStyles* styles = nullptr;   // 화면의 건물 색·숨김
	const World::Objects* items         = nullptr;   // 화면에 있는 물체들
	std::unordered_set<uint64_t> hidden;             // 충돌 면에서 뺀 숨긴 건물. 뒤에서 읽는 동안에는 고치지 않음
	uint32_t hiddenRevision    = 0;                  // hidden을 마지막으로 맞춘 번호
	bool     isBuildingChanged = false;              // 건물 타일이 바뀌어 모두 다시 읽어야 하는지
	bool isErrorLogged = false;      // 계산 오류를 이미 기록했는지. 한 번만 적음

	// 물체의 위치와 회전
	struct Placement
	{
		JPH::Vec3 place; // 원점 기준 (동, 북, 위) m
		JPH::Quat turn;  // 회전
	};

	// 계산 중인 물체 하나
	struct Moving
	{
		JPH::BodyID id;            // Jolt 물체 번호
		Placement before, now;     // 마지막 계산 앞뒤의 위치
		bool isSettled = false;    // 멈춘 위치까지 화면에 반영함
	};
	std::map<int32_t, Moving> bodies; // 물체 번호 -> 물체

	// 걷는 캐릭터 하나
	struct Walker
	{
		JPH::Ref<JPH::CharacterVirtual> body; // Jolt 캐릭터
		CharacterInfo info;                   // 키, 무게 등
		glm::vec2 wantedVelocity{ 0.0f };     // 걸으려는 속도 (동, 북) m/s
		float jumpSpeed = 0.0f;               // 다음 계산에서 뛰어오를 속도 (m/s). 0이면 뛰지 않음
		JPH::Vec3 before, now;                // 마지막 계산 앞뒤의 발 위치
	};
	std::map<int32_t, Walker> walkers; // 물체 번호 -> 캐릭터

	// 마지막 두 계산 사이에서 지금 화면의 위치 (0~1)
	float GetBlendRatio() const { return static_cast<float>(std::clamp(remaining / step, 0.0, 1.0)); }

	// 충돌 면을 만들 점과 삼각형
	struct Mesh
	{
		JPH::VertexList vertices;           // 원점 기준 (동, 북, 위) m
		JPH::IndexedTriangleList triangles; // 점 번호 셋씩
	};

	// 점 번호 셋으로 삼각형을 추가
	void AddTriangle(Mesh& mesh, uint32_t first, uint32_t second, uint32_t third) const
	{
		mesh.triangles.push_back(JPH::IndexedTriangle(first, second, third, 0));
	}

	// 타일 하나의 땅. data: 이 타일이나, 자료가 없어 대신 쓰는 상위 타일(source)의 높이. 없으면 바다
	Mesh MakeTerrain(const World::TileKey& key, const World::TerrainData* data, const World::TileKey& source) const
	{
		const int32_t skip        = quality == PhysicsQuality::Precise || isFineGround ? 1 : 2; // 높이 칸을 몇 개마다 쓸지
		const int32_t vertexCount = (World::kGridSize - 1) / skip + 1;                          // 한 변의 점 수
		const World::TilePatch patch = globe.MakePatch(key);
		Mesh mesh;

		// 상위 타일 안에서 이 타일이 차지하는 크기와 왼쪽 위 (0~1)
		const double tileRatio = std::ldexp(1.0, source.z - key.z);
		const double left      = key.x * tileRatio - source.x;
		const double top       = key.y * tileRatio - source.y;

		// 점
		mesh.vertices.reserve(static_cast<size_t>(vertexCount) * vertexCount);
		for (int32_t row = 0; row < vertexCount; row++) {
			for (int32_t column = 0; column < vertexCount; column++) {
				float height = data ? World::InterpolateHeight(data->tile,
					left + tileRatio * column / (vertexCount - 1), top + tileRatio * row / (vertexCount - 1)) : 0.0f;
				glm::vec3 position = ToLocal(patch.origin + glm::dvec3(patch.GetPosition(
					static_cast<float>(column) / (vertexCount - 1), static_cast<float>(row) / (vertexCount - 1), height)));
				mesh.vertices.push_back(JPH::Float3(position.x, position.y, position.z));
			}
		}

		// 화면과 같은 대각선으로 칸마다 삼각형 둘
		for (int32_t row = 0; row + 1 < vertexCount; row++) {
			for (int32_t column = 0; column + 1 < vertexCount; column++) {
				uint32_t northWest = row * vertexCount + column;
				uint32_t northEast = northWest + 1;
				uint32_t southWest = northWest + vertexCount;
				uint32_t southEast = southWest + 1;
				AddTriangle(mesh, northWest, southWest, southEast);
				AddTriangle(mesh, northWest, southEast, northEast);
			}
		}
		return mesh;
	}

	// 타일 하나의 건물들. 하나씩 숨긴 건물은 뺌
	Mesh MakeBuildings(const World::TileKey& key, const World::BuildingData& data) const
	{
		const World::TilePatch patch = globe.MakePatch(key);
		const float scale = data.tile.header.range / 32767.0f; // 저장된 정수를 타일 크기에 대한 비율로 바꿈
		Mesh mesh;
		for (const World::BuildingVertex& vertex : data.vertices) {
			glm::vec3 position = ToLocal(patch.origin + glm::dvec3(patch.GetPosition(
				0.5f + vertex.x * scale, 0.5f - vertex.y * scale, World::UnpackHeight(vertex.height))));
			mesh.vertices.push_back(JPH::Float3(position.x, position.y, position.z));
		}
		for (size_t i = 0; i + 2 < data.indices.size(); i += 3) {
			const World::BuildingRecord& record = data.tile.records[data.vertices[data.indices[i]].index];
			if (!hidden.empty() && hidden.count(World::BuildingStyles::GetBuildingId(record))) continue;
			AddTriangle(mesh, data.indices[i], data.indices[i + 1], data.indices[i + 2]);
		}
		return mesh;
	}

	// 삼각형들을 Jolt 충돌 면으로 만듦. 비었거나 실패하면 nullptr
	static JPH::ShapeRefC MakeShape(Mesh mesh)
	{
		if (mesh.triangles.empty()) return nullptr;
		JPH::MeshShapeSettings settings(std::move(mesh.vertices), std::move(mesh.triangles)); // 겹친 점과 넓이가 0인 삼각형은 Jolt가 정리
		JPH::Shape::ShapeResult result = settings.Create();
		if (result.HasError()) {
			World::Log(std::string("충돌 면을 만들지 못함: ") + result.GetError().c_str());
			return nullptr;
		}
		return result.Get();
	}

	// ---- 땅과 건물 넣기 ----

	// 읽을 타일 하나
	struct Work
	{
		World::TileKey key;       // 타일 번호
		bool isGround;            // 땅을 넣을지
		bool isBuilding;          // 건물을 넣을지
	};

	// 읽어서 만든 충돌 면
	struct Ground
	{
		// 타일 하나의 땅이나 건물
		struct Piece
		{
			int64_t tile;              // 타일 번호 (TileKey::GetId)
			bool    isBuilding;        // true면 건물, false면 땅
			JPH::ShapeRefC shape;      // 충돌 면. 없으면 nullptr
			std::vector<uint64_t> ids; // 타일에 든 건물 번호
		};
		std::vector<Piece> pieces;
		int32_t triangles = 0;         // 삼각형 수
	};
	std::future<Ground> loading;  // 뒤에서 읽는 중인 땅
	std::set<int64_t> readyTiles; // 실제로 들어간 땅 타일

	// 숨긴 건물이나 건물 타일이 바뀌었으면 다시 읽을 타일을 찾음. 뒤에서 읽는 것이 없을 때만 부름
	std::vector<Work> FindChangedBuildings()
	{
		std::vector<Work> works;
		if (hiddenRevision == styles->GetHiddenRevision() && !isBuildingChanged) return works;
		std::unordered_set<uint64_t> previous = std::exchange(hidden, styles->GetHidden());
		for (const auto& [tile, building] : buildingTiles) {
			const bool isChanged = isBuildingChanged || std::any_of(building.ids.begin(), building.ids.end(),
				[&](uint64_t id) { return previous.count(id) != hidden.count(id); });
			if (isChanged) works.push_back({ building.key, false, true });
		}
		hiddenRevision    = styles->GetHiddenRevision();
		isBuildingChanged = false;
		return works;
	}

	// 타일들을 뒤에서 읽기 시작. 다 읽은 것은 Update에서 넣음
	void StartLoading(std::vector<Work> works)
	{
		if (works.empty()) return;
		loading = std::async(std::launch::async, [this, works = std::move(works)] {
			std::atomic<size_t> next{ 0 };
			return Load(works, next);
		});
	}

	// 둘레(radius m) 안에서 아직 넣지 않은 타일을 찾아 넣은 것으로 표시
	std::vector<Work> FindMissingTiles(double longitude, double latitude, double radius, bool hasBuildings)
	{
		const glm::dvec2 center = Geo::LonLatToTile({ longitude, latitude }, World::kTerrainMaxZoom);
		// 타일 한 변의 길이 (m)와 둘레 (타일 수)
		const double tileMeters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(latitude * Geo::kDegToRad) / std::ldexp(1.0, World::kTerrainMaxZoom);
		const double reach      = radius / tileMeters;
		std::vector<Work> works;
		for (int32_t y = static_cast<int32_t>(std::floor(center.y - reach)); y <= center.y + reach; y++) {
			for (int32_t x = static_cast<int32_t>(std::floor(center.x - reach)); x <= center.x + reach; x++) {
				World::TileKey key{ World::kTerrainMaxZoom, x, y };
				bool isGround   = groundTiles.insert(key.GetId()).second;
				bool isBuilding = hasBuildings && buildingTiles.try_emplace(key.GetId(), BuildingGround{ key }).second;
				if (isGround || isBuilding) works.push_back({ key, isGround, isBuilding });
			}
		}
		return works;
	}

	// 타일을 읽어 충돌 면을 만듦. 여러 스레드에서 next를 나눠 가짐
	Ground Load(const std::vector<Work>& works, std::atomic<size_t>& next) const
	{
		Ground result;
		auto loadTerrain  = World::MakeTerrainLoader(tileFile, worldFile, isFlat);
		auto loadBuilding = World::MakeBuildingLoader(tileFile, isFlat);
		for (size_t i = next++; i < works.size(); i = next++) {
			const World::TileKey key = works[i].key;

			// 충돌 면을 만들어 결과에 더함
			auto addPiece = [&](Mesh mesh, bool isBuilding, std::vector<uint64_t> ids) {
				result.triangles += static_cast<int32_t>(mesh.triangles.size());
				result.pieces.push_back({ key.GetId(), isBuilding, MakeShape(std::move(mesh)), std::move(ids) });
			};

			// 땅. 화면처럼 자료가 있는 상위 타일을 씀
			if (works[i].isGround) {
				World::TileKey source = key;
				auto terrain = loadTerrain(source);
				while (!terrain && source.z > 0 && !World::IsSeaTile(source, !worldFile.empty())) {
					source = source.GetParent();
					terrain = loadTerrain(source);
				}
				addPiece(MakeTerrain(key, terrain.get(), source), false, {});
			}

			// 건물. 모두 숨겨 삼각형이 없어도 넣어야 전에 넣은 것을 지울 수 있음. 읽지 못하면 전의 것을 그대로 둠
			if (works[i].isBuilding) {
				if (auto buildings = loadBuilding(key)) {
					std::vector<uint64_t> ids;
					for (const World::BuildingRecord& record : buildings->tile.records) ids.push_back(World::BuildingStyles::GetBuildingId(record));
					addPiece(MakeBuildings(key, *buildings), true, std::move(ids));
				}
			}
		}
		return result;
	}

	// Jolt 물체를 없애고, 그 위에 얹혀 쉬던 물체가 떨어지도록 둘레를 깨움
	void RemoveBody(const JPH::BodyID& body)
	{
		JPH::BodyInterface& bodyInterface = system.GetBodyInterface();
		JPH::AABox bounds = bodyInterface.GetTransformedShape(body).GetWorldSpaceBounds();
		bounds.ExpandBy(JPH::Vec3::sReplicate(0.1f));
		bodyInterface.RemoveBody(body);
		bodyInterface.DestroyBody(body);
		bodyInterface.ActivateBodiesInAABox(bounds, {}, {});
	}

	// 만들어 둔 충돌 면을 물리 세계에 고정된 물체로 넣음. 다시 읽은 건물이면 전의 것과 바꿈
	void Insert(const Ground& ground)
	{
		for (const Ground::Piece& piece : ground.pieces) {
			JPH::BodyID body;
			if (piece.shape) {
				JPH::BodyCreationSettings settings(piece.shape, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static, kFixed);
				settings.mFriction = 0.7f;
				settings.mEnhancedInternalEdgeRemoval = true; // 삼각형 경계에 걸려 튀지 않게
				body = system.GetBodyInterface().CreateAndAddBody(settings, JPH::EActivation::DontActivate);
			}
			if (piece.isBuilding) {
				BuildingGround& building = buildingTiles[piece.tile];
				if (!building.body.IsInvalid()) RemoveBody(building.body);
				building.body = body;
				building.ids  = piece.ids;
			}
			else if (!body.IsInvalid()) readyTiles.insert(piece.tile); // 만들지 못한 땅은 없는 땅으로 둠
		}
	}

	// 캐릭터가 땅이나 물체를 딛고 있는지. 막 뛰어오른 동안은 아님
	static bool IsStanding(const JPH::CharacterVirtual& body)
	{
		return body.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround &&
			body.GetLinearVelocity().GetZ() - body.GetGroundVelocity().GetZ() < 0.1f;
	}

	// 캐릭터를 계산 간격 한 번만큼 움직임
	void StepWalker(Walker& walker)
	{
		JPH::CharacterVirtual& body = *walker.body;
		const float stepSeconds = static_cast<float>(step);
		const JPH::Vec3 gravity = system.GetGravity();
		const JPH::Vec3 up      = JPH::Vec3::sAxisZ();
		const float riseSpeed   = (std::max)((walker.now - walker.before).GetZ() / stepSeconds, 0.0f); // 지난 계산에서 실제로 오른 속도
		walker.before = walker.now;

		// 딛고 있는 땅
		body.UpdateGroundVelocity(); // 움직이는 물체 위에 서 있으면 함께 움직임
		JPH::Vec3 groundVelocity = body.GetGroundVelocity();
		const bool isOnGround = IsStanding(body);

		// 속도 = 땅이나 떨어지던 속도 + 뛰어오르기 + 중력 + 걷기
		// 가파른 비탈로는 못 올라감
		JPH::Vec3 walkVelocity = body.CancelVelocityTowardsSteepSlopes(JPH::Vec3(walker.wantedVelocity.x, walker.wantedVelocity.y, 0.0f));
		JPH::Vec3 velocity = isOnGround ? groundVelocity : up * (std::min)(body.GetLinearVelocity().GetZ(), riseSpeed); // 머리가 막히면 바로 떨어짐
		if (isOnGround && walker.jumpSpeed > 0.0f) velocity += up * walker.jumpSpeed;
		walker.jumpSpeed = 0.0f;
		body.SetLinearVelocity(velocity + gravity * stepSeconds + walkVelocity);

		// 부딪히며 이동
		JPH::CharacterVirtual::ExtendedUpdateSettings settings;
		settings.mStickToFloorStepDown = up * -(walker.info.stepHeight + 0.1f); // 내리막과 계단에서 떠오르지 않고 붙어 내려감
		settings.mWalkStairsStepUp     = up * walker.info.stepHeight;
		body.ExtendedUpdate(stepSeconds, gravity, settings,
			system.GetDefaultBroadPhaseLayerFilter(kMoving), system.GetDefaultLayerFilter(kMoving), {}, {}, memory);
		walker.now = JPH::Vec3(body.GetPosition());
	}
};

namespace
{
	// 물체의 지금 위치와 회전을 읽어 placement에 넣음
	template <class T> void ReadPlacement(const JPH::BodyInterface& bodyInterface, const JPH::BodyID& id, T& placement)
	{
		JPH::RVec3 place;
		bodyInterface.GetPositionAndRotation(id, place, placement.turn);
		placement.place = JPH::Vec3(place);
	}
}

Physics::Physics() = default;
Physics::~Physics() { Stop(); }

// 시작 지점을 원점으로 물리 세계를 새로 만듦
void Physics::Start(World::WorldScene& scene, double longitude, double latitude, PhysicsQuality quality, bool isFineGround)
{
	Stop();
	PrepareJolt();
	m_simulation = std::make_unique<Simulation>();
	Simulation& simulation = *m_simulation;
	simulation.quality      = quality;
	simulation.isFineGround = isFineGround;
	simulation.step         = quality == PhysicsQuality::Precise ? 1.0 / 240.0 : 1.0 / 60.0;

	// 원점과 축
	simulation.globe.m_isGlobe = true;
	simulation.origin = simulation.globe.ToWorld({ longitude, latitude, 0.0 });
	simulation.axes   = simulation.globe.GetAxes({ longitude, latitude, 0.0 });
	simulation.styles    = &scene.GetStyles();
	simulation.items     = &scene.GetItems();
	simulation.tileFile  = scene.GetTileFile();
	simulation.worldFile = scene.GetWorldFile();
	simulation.isFlat    = !scene.GetSettings().isShowRelief;

	// Jolt 설정. 물체 8192개, 동시에 가까운 쌍 16384개, 접촉 8192개까지
	simulation.system.Init(8192, 0, 16384, 8192, simulation.layers, simulation.layerToBroad, simulation.layerPair);
	simulation.system.SetGravity(JPH::Vec3(0.0f, 0.0f, -9.80665f));
	simulation.contacts.m_bodyInterface = &simulation.system.GetBodyInterface();
	simulation.system.SetContactListener(&simulation.contacts);
	JPH::PhysicsSettings settings;
	if (quality == PhysicsQuality::Precise) { settings.mNumVelocitySteps = 20; settings.mNumPositionSteps = 6; }
	simulation.system.SetPhysicsSettings(settings);
}

// 뒤에서 읽는 것을 기다린 뒤 모든 물체를 없앰
void Physics::Stop()
{
	if (!m_simulation) return;
	if (m_simulation->loading.valid()) m_simulation->loading.wait();
	m_simulation->walkers.clear();
	JPH::BodyIDVector ids;
	m_simulation->system.GetBodies(ids);
	JPH::BodyInterface& bodyInterface = m_simulation->system.GetBodyInterface();
	for (const JPH::BodyID& id : ids) {
		bodyInterface.RemoveBody(id);
		bodyInterface.DestroyBody(id);
	}
	m_simulation.reset();
	m_lastMilliseconds = 0.0;
}

// 둘레의 땅과 건물을 스레드 4개로 읽어 바로 넣음. 다 넣을 때까지 기다림
int32_t Physics::AddGround(double longitude, double latitude, double radius, bool hasBuildings)
{
	if (!m_simulation) return 0;
	Simulation& simulation = *m_simulation;
	if (simulation.loading.valid()) simulation.Insert(simulation.loading.get()); // 뒤에서 읽던 땅이 겹칠 수 있으므로 먼저 넣음

	std::vector<Simulation::Work> works = simulation.FindChangedBuildings();
	const std::vector<Simulation::Work> missing = simulation.FindMissingTiles(longitude, latitude, radius, hasBuildings);
	works.insert(works.end(), missing.begin(), missing.end());
	std::atomic<size_t> next{ 0 }; // 다음에 읽을 works의 번호
	std::vector<std::future<Simulation::Ground>> workers;
	for (int32_t i = 0; i < 4; i++) workers.push_back(std::async(std::launch::async, [&] { return simulation.Load(works, next); }));

	int32_t triangleCount = 0;
	for (auto& worker : workers) {
		Simulation::Ground ground = worker.get();
		triangleCount += ground.triangles;
		simulation.Insert(ground);
	}
	simulation.system.OptimizeBroadPhase();
	return triangleCount;
}

// 둘레의 땅과 건물을 뒤에서 읽기 시작. 다 읽은 것은 Update에서 넣음
void Physics::ExtendGround(double longitude, double latitude, double radius)
{
	if (!m_simulation || m_simulation->loading.valid()) return; // 하나씩 읽음. 끝나면 다음 프레임에 그때 위치로 다시 확인
	m_simulation->StartLoading(m_simulation->FindMissingTiles(longitude, latitude, radius, true));
}

// 넣어 둔 건물을 다음 Update부터 뒤에서 다시 읽어 바꿈
void Physics::ReloadBuildings()
{
	if (m_simulation) m_simulation->isBuildingChanged = true;
}

// 이 지점이 든 타일의 땅이 들어갔는지
bool Physics::HasGround(double longitude, double latitude) const
{
	if (!m_simulation) return false;
	const glm::dvec2 tile = glm::floor(Geo::LonLatToTile({ longitude, latitude }, World::kTerrainMaxZoom));
	return m_simulation->readyTiles.count(World::TileKey{ World::kTerrainMaxZoom, static_cast<int32_t>(tile.x), static_cast<int32_t>(tile.y) }.GetId()) > 0;
}

// 화면의 물체와 같은 모양의 Jolt 물체를 만들어 넣음
bool Physics::AddBody(int32_t shapeId, const World::Shape& shape, const BodyInfo& info)
{
	if (!m_simulation) return false;
	Simulation& simulation = *m_simulation;
	Remove(shapeId); // 같은 물체를 다시 넣으면 새로 만듦

	// 모양, 회전, 위치
	const JPH::ShapeRefC collisionShape = MakeBodyShape(shape);
	if (!collisionShape) return false;
	const JPH::Quat turn  = JPH::Quat(shape.rotation.x, shape.rotation.y, shape.rotation.z, shape.rotation.w).Normalized();
	const JPH::Vec3 place = ToJolt(simulation.FromLonLat(shape.lonLat));

	// 감지 영역은 움직이지 않아도 깨어 있는 Kinematic으로 만들어야 안에서 멈춘 물체를 나간 것으로 잘못 알리지 않음
	const JPH::EMotionType motion = info.isSensor ? JPH::EMotionType::Kinematic : info.isFixed ? JPH::EMotionType::Static : JPH::EMotionType::Dynamic;
	const bool isStill = info.isFixed && !info.isSensor;

	// 물체의 성질
	JPH::BodyCreationSettings settings(collisionShape, JPH::RVec3(place), turn, motion, isStill ? kFixed : kMoving);
	settings.mUserData       = static_cast<uint32_t>(shapeId) | (info.isGroundReported ? kReportGround : 0);
	settings.mIsSensor       = info.isSensor;
	settings.mFriction       = info.friction;
	settings.mRestitution    = info.bounce;
	settings.mLinearDamping  = info.linearDamping;
	settings.mAngularDamping = info.angularDamping;
	if (!info.isSensor) settings.mLinearVelocity = ToJolt(info.velocity);
	settings.mMaxLinearVelocity = 500.0f; // m/s
	settings.mEnhancedInternalEdgeRemoval = true; // 삼각형 경계에 걸려 튀지 않게
	settings.mMotionQuality = simulation.quality == PhysicsQuality::Precise ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
	if (motion == JPH::EMotionType::Dynamic) { // 무게는 정한 값을 쓰고 회전 관성은 모양에서 계산
		settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
		settings.mMassPropertiesOverride.mMass = info.mass;
	}

	// 물리 세계에 넣음
	JPH::BodyID id = simulation.system.GetBodyInterface().CreateAndAddBody(settings, isStill ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
	if (id.IsInvalid()) return false;
	simulation.bodies[shapeId] = { id, { place, turn }, { place, turn }, isStill || info.isSensor };
	return true;
}

// 물체나 캐릭터를 없애고 닿아 있던 것은 떨어진 것으로 알림
void Physics::Remove(int32_t shapeId)
{
	if (!m_simulation) return;
	if (!m_simulation->walkers.count(shapeId) && !m_simulation->bodies.count(shapeId)) return;
	m_simulation->walkers.erase(shapeId);
	m_simulation->contacts.Forget(shapeId);
	auto found = m_simulation->bodies.find(shapeId);
	if (found == m_simulation->bodies.end()) return;
	m_simulation->RemoveBody(found->second.id);
	m_simulation->bodies.erase(found);
}

// 물체의 속도에 velocityChange(동, 북, 위 m/s)를 더함
void Physics::Push(int32_t shapeId, const glm::vec3& velocityChange)
{
	if (!m_simulation) return;
	auto found = m_simulation->bodies.find(shapeId);
	if (found != m_simulation->bodies.end()) m_simulation->system.GetBodyInterface().AddLinearVelocity(found->second.id, ToJolt(velocityChange));
}

// 물체의 속도 (동, 북, 위) m/s. 없는 물체면 0
glm::vec3 Physics::GetVelocity(int32_t shapeId) const
{
	if (!m_simulation) return glm::vec3(0.0f);
	auto found = m_simulation->bodies.find(shapeId);
	return found == m_simulation->bodies.end() ? glm::vec3(0.0f) : ToGlm(m_simulation->system.GetBodyInterface().GetLinearVelocity(found->second.id));
}

// 물체가 깨어 있어 계산되고 있는지
bool Physics::IsMoving(int32_t shapeId) const
{
	if (!m_simulation) return false;
	auto found = m_simulation->bodies.find(shapeId);
	return found != m_simulation->bodies.end() && m_simulation->system.GetBodyInterface().IsActive(found->second.id);
}

// 지난 시간만큼 일정한 간격으로 나누어 계산하고 화면의 물체를 옮김
void Physics::Update(double seconds, World::Objects& objects)
{
	if (!m_simulation) return;
	Simulation& simulation = *m_simulation;

	// 뒤에서 읽던 땅이 다 되었으면 넣음
	if (simulation.loading.valid() && simulation.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		simulation.Insert(simulation.loading.get());
	if (!simulation.loading.valid()) simulation.StartLoading(simulation.FindChangedBuildings());

	// 화면에서 지운 물체는 계산에서도 뺌
	std::vector<int32_t> removedIds;
	for (const auto& [shapeId, body] : simulation.bodies)    if (!objects.HasShape(shapeId)) removedIds.push_back(shapeId);
	for (const auto& [shapeId, walker] : simulation.walkers) if (!objects.HasShape(shapeId)) removedIds.push_back(shapeId);
	for (int32_t shapeId : removedIds) Remove(shapeId);

	// 모두 멈춰 있고 화면에도 반영했으면 쉼
	JPH::BodyInterface& bodyInterface = simulation.system.GetBodyInterface();
	const bool isBusy = simulation.system.GetNumActiveBodies(JPH::EBodyType::RigidBody) > 0 || !simulation.walkers.empty();
	if (!isBusy && std::all_of(simulation.bodies.begin(), simulation.bodies.end(), [](const auto& body) { return body.second.isSettled; })) {
		simulation.remaining = 0.0;
		m_lastMilliseconds   = 0.0;
		return;
	}

	// 화면이 느려져도 계산 간격은 일정하게
	auto start = std::chrono::steady_clock::now();
	const bool isStepping = simulation.remaining + seconds >= simulation.step;
	for (simulation.remaining += seconds; simulation.remaining >= simulation.step; simulation.remaining -= simulation.step) {
		const bool isLast = simulation.remaining < 2.0 * simulation.step;

		// 마지막 계산 앞의 위치
		if (isLast) {
			for (auto& [shapeId, body] : simulation.bodies) {
				if (!body.isSettled || bodyInterface.IsActive(body.id)) ReadPlacement(bodyInterface, body.id, body.before);
			}
		}

		// 물체와 캐릭터를 한 번 계산
		JPH::EPhysicsUpdateError error = simulation.system.Update(static_cast<float>(simulation.step), 1, &simulation.memory, &simulation.jobs);
		simulation.contacts.Settle();
		if (error != JPH::EPhysicsUpdateError::None && !simulation.isErrorLogged) {
			simulation.isErrorLogged = true;
			World::Log("물리: 한꺼번에 맞닿은 물체가 너무 많아 일부 충돌을 계산하지 못함");
		}
		for (auto& [shapeId, walker] : simulation.walkers) simulation.StepWalker(walker);

		// 마지막 계산 뒤의 위치
		if (isLast) {
			for (auto& [shapeId, body] : simulation.bodies) {
				bool isActive = bodyInterface.IsActive(body.id);
				if (body.isSettled && !isActive) continue;
				ReadPlacement(bodyInterface, body.id, body.now);
				body.isSettled = false;
			}
		}
	}
	if (isStepping) m_lastMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

	// 화면 주기와 계산 간격이 다르면 끊겨 보이므로 마지막 두 계산 사이의 위치를 보여 줌
	const float blendRatio = simulation.GetBlendRatio();
	for (auto& [shapeId, body] : simulation.bodies) {
		if (body.isSettled) continue;
		const bool isActive = bodyInterface.IsActive(body.id);
		World::Shape* shape = objects.GetShape(shapeId);
		if (!shape) continue;
		if (body.now.place.GetZ() < -1000.0f) { // 땅이 없는 곳으로 떨어진 물체는 멈춤
			bodyInterface.DeactivateBody(body.id);
			body.isSettled = true;
			continue;
		}
		JPH::Vec3 place = isActive ? body.before.place + (body.now.place - body.before.place) * blendRatio : body.now.place;
		JPH::Quat turn  = isActive ? body.before.turn.SLERP(body.now.turn, blendRatio).Normalized() : body.now.turn;
		shape->lonLat   = simulation.ToLonLat(ToGlm(place));
		shape->rotation = glm::quat(turn.GetW(), turn.GetX(), turn.GetY(), turn.GetZ());
		body.isSettled  = !isActive;
	}

	// 캐릭터는 발에서 키의 절반만큼 올린 곳이 물체의 가운데
	for (auto& [shapeId, walker] : simulation.walkers) {
		if (World::Shape* shape = objects.GetShape(shapeId)) {
			JPH::Vec3 feet = walker.before + (walker.now - walker.before) * blendRatio;
			shape->lonLat = simulation.ToLonLat(ToGlm(feet) + glm::vec3(0.0f, 0.0f, walker.info.height * 0.5f));
		}
	}
}

// 모아 둔 접촉을 꺼내며 닿은 곳을 경위도로 바꿈
std::vector<ContactEvent> Physics::TakeContacts()
{
	std::vector<ContactEvent> events;
	if (!m_simulation) return events;
	for (const Contacts::Event& event : m_simulation->contacts.Take()) {
		events.push_back({ event.first, event.second, event.isBegin, event.speed, event.isBegin ? m_simulation->ToLonLat(event.place) : glm::dvec3(0.0) });
	}
	return events;
}

// 두 지점 사이에서 처음 막히는 곳
RayHit Physics::Raycast(const glm::dvec3& from, const glm::dvec3& to, int32_t ignoredId) const
{
	RayHit hit;
	if (!m_simulation) return hit;
	const Simulation& simulation = *m_simulation;
	const glm::vec3 start = simulation.FromLonLat(from);
	const glm::vec3 end   = simulation.FromLonLat(to);
	JPH::RRayCast ray{ JPH::RVec3(ToJolt(start)), ToJolt(end - start) };
	JPH::RayCastResult result;
	if (!simulation.system.GetNarrowPhaseQuery().CastRay(ray, result, {}, {}, RayFilter(*simulation.items, ignoredId))) return hit;
	hit.isHit   = true;
	hit.ratio   = result.mFraction;
	hit.shapeId = GetShapeId(simulation.system.GetBodyInterface().GetUserData(result.mBodyID));
	hit.lonLat  = simulation.ToLonLat(start + (end - start) * result.mFraction);
	return hit;
}

// 캡슐 모양의 걷는 캐릭터를 발 위치에 세움
bool Physics::AddCharacter(int32_t shapeId, const glm::dvec3& feet, const CharacterInfo& info)
{
	if (!m_simulation || info.radius <= 0.0f || info.height <= info.radius * 2.0f) return false;
	Simulation& simulation = *m_simulation;
	Remove(shapeId);

	// 발이 원점이 되도록 Y축으로 선 캡슐을 세워 올림
	JPH::RefConst<JPH::Shape> capsule = new JPH::CapsuleShape(info.height * 0.5f - info.radius, info.radius);
	JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
	settings->mShape = new JPH::RotatedTranslatedShape(JPH::Vec3(0.0f, 0.0f, info.height * 0.5f),
		JPH::Quat::sRotation(JPH::Vec3::sAxisX(), JPH::JPH_PI * 0.5f), capsule);
	settings->mUp = JPH::Vec3::sAxisZ();
	settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisZ(), -info.radius); // 아래쪽 둥근 면에 닿은 것만 딛고 선 것으로 봄
	settings->mMaxSlopeAngle = JPH::DegreesToRadians(info.maxSlope);
	settings->mMass          = info.mass;
	settings->mMaxStrength   = info.pushForce;
	settings->mEnhancedInternalEdgeRemoval = true; // 삼각형 경계에 걸려 튀지 않게

	// 캐릭터를 만들어 접촉 알림을 연결
	Simulation::Walker walker;
	walker.info = info;
	walker.before = walker.now = ToJolt(simulation.FromLonLat(feet));
	walker.body = new JPH::CharacterVirtual(settings, JPH::RVec3(walker.now), JPH::Quat::sIdentity(), static_cast<uint32_t>(shapeId), &simulation.system);
	walker.body->SetListener(&simulation.contacts);
	simulation.walkers[shapeId] = walker;
	return true;
}

// 캐릭터가 걸으려는 속도를 정함. 다음 계산부터 쓰임
void Physics::MoveCharacter(int32_t shapeId, const glm::vec2& velocity)
{
	if (!m_simulation) return;
	auto found = m_simulation->walkers.find(shapeId);
	if (found != m_simulation->walkers.end()) found->second.wantedVelocity = velocity;
}

// 땅을 딛고 있으면 다음 계산에서 speed(m/s)로 뛰어오르게 함
bool Physics::Jump(int32_t shapeId, float speed)
{
	if (!m_simulation) return false;
	auto found = m_simulation->walkers.find(shapeId);
	if (found == m_simulation->walkers.end()) return false;
	Simulation::Walker& walker = found->second;
	if (walker.jumpSpeed > 0.0f || !Simulation::IsStanding(*walker.body)) return false; // 이미 뛰기로 했거나 공중에 있음
	walker.jumpSpeed = speed;
	return true;
}

// 캐릭터를 멈춘 채로 그 자리에 바로 옮김
void Physics::PlaceCharacter(int32_t shapeId, const glm::dvec3& feet)
{
	if (!m_simulation) return;
	Simulation& simulation = *m_simulation;
	auto found = simulation.walkers.find(shapeId);
	if (found == simulation.walkers.end()) return;
	Simulation::Walker& walker = found->second;
	walker.before = walker.now = ToJolt(simulation.FromLonLat(feet));
	walker.body->SetPosition(JPH::RVec3(walker.now));
	walker.body->SetLinearVelocity(JPH::Vec3::sZero());
	walker.body->RefreshContacts(simulation.system.GetDefaultBroadPhaseLayerFilter(kMoving),
		simulation.system.GetDefaultLayerFilter(kMoving), {}, {}, simulation.memory);
}

// 캐릭터의 위치, 속도, 땅을 딛고 있는지. 없는 캐릭터면 모두 0
CharacterState Physics::GetCharacter(int32_t shapeId) const
{
	CharacterState state;
	if (!m_simulation) return state;
	auto found = m_simulation->walkers.find(shapeId);
	if (found == m_simulation->walkers.end()) return state;
	const Simulation::Walker& walker = found->second;
	state.feet       = m_simulation->ToLonLat(ToGlm(walker.before + (walker.now - walker.before) * m_simulation->GetBlendRatio()));
	state.velocity   = ToGlm(walker.now - walker.before) / static_cast<float>(m_simulation->step); // 벽에 막힌 만큼 뺀 실제 속도
	state.isOnGround = Simulation::IsStanding(*walker.body);
	return state;
}
