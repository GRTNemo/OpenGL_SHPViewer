#include <pch.h>
#include <set>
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
	class LayerNames final : public JPH::BroadPhaseLayerInterface
	{
	public:
		JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
		JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override { return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(layer)); }
		const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const { return layer == JPH::BroadPhaseLayer(0) ? "fixed" : "moving"; }
	};
	class LayerToBroad final : public JPH::ObjectVsBroadPhaseLayerFilter
	{
	public:
		bool ShouldCollide(JPH::ObjectLayer a, JPH::BroadPhaseLayer b) const override { return a == kMoving || b == JPH::BroadPhaseLayer(kMoving); }
	};
	class LayerPair final : public JPH::ObjectLayerPairFilter
	{
	public:
		bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override { return a == kMoving || b == kMoving; }
	};

	void PrepareJolt() // 프로그램에서 한 번만
	{
		static const bool isReady = [] {
			JPH::RegisterDefaultAllocator();
			JPH::Factory::sInstance = new JPH::Factory();
			JPH::RegisterTypes();
			return true;
		}();
		(void)isReady;
	}
	JPH::Vec3 ToJolt(const glm::vec3& v) { return { v.x, v.y, v.z }; }
	glm::vec3 ToGlm(const JPH::Vec3& v) { return { v.GetX(), v.GetY(), v.GetZ() }; }

	// 물체에 붙이는 값: 물체 번호와, 땅에 닿은 것도 알릴지. 땅·건물은 0
	constexpr uint64_t kReportGround = 1ull << 32;
	int32_t GetShapeId(uint64_t data) { return static_cast<int32_t>(data & 0xFFFFFFFFull); }

	// Jolt가 알려 주는 접촉은 면 하나하나의 것이라, 두 물체 사이의 접촉 수를 세어 처음 닿을 때와 마지막으로 떨어질 때만 남긴다.
	// 물체끼리의 접촉은 계산 중인 여러 스레드에서 불리므로 목록에 모아 두었다가 메인 스레드에서 꺼낸다
	class Contacts final : public JPH::ContactListener, public JPH::CharacterContactListener
	{
	public:
		struct Event { int32_t first, second; bool isBegin; float speed; glm::vec3 place; };

		void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold, JPH::ContactSettings&) override
		{
			int32_t first = GetShapeId(a.GetUserData()), second = GetShapeId(b.GetUserData());
			if (!first && !second) return;
			if ((!first && !(b.GetUserData() & kReportGround)) || (!second && !(a.GetUserData() & kReportGround))) return;
			JPH::RVec3 place = manifold.GetWorldSpaceContactPointOn1(0);
			float speed = (a.GetPointVelocity(place) - b.GetPointVelocity(place)).Dot(manifold.mWorldSpaceNormal);
			std::lock_guard lock(m_mutex);
			const JPH::SubShapeIDPair pair(a.GetID(), manifold.mSubShapeID1, b.GetID(), manifold.mSubShapeID2);
			m_ended.erase(pair); // 잠들었다 깨어나 그대로 닿아 있음
			if (m_touching.emplace(pair, std::make_pair(first, second)).second) Begin(first, second, speed, ToGlm(JPH::Vec3(place)));
		}
		void OnContactRemoved(const JPH::SubShapeIDPair& pair) override
		{
			std::lock_guard lock(m_mutex);
			if (m_touching.count(pair)) m_ended.insert(pair);
		}
		// 계산 한 번이 끝날 때마다 부름. Jolt는 물체가 멈춰 잠들 때도 접촉이 끝났다고 알리므로, 둘 다 잠든 동안은 닿은 것으로 두고 깨어난 뒤에도 접촉이 없을 때 떨어진 것으로 봄
		void Settle()
		{
			std::lock_guard lock(m_mutex);
			for (auto it = m_ended.begin(); it != m_ended.end();) {
				const JPH::BodyID a = it->GetBody1ID(), b = it->GetBody2ID();
				if (bodies->IsAdded(a) && bodies->IsAdded(b) && !bodies->IsActive(a) && !bodies->IsActive(b)) { ++it; continue; }
				auto found = m_touching.find(*it);
				if (found != m_touching.end()) { End(found->second.first, found->second.second); m_touching.erase(found); }
				it = m_ended.erase(it);
			}
		}
		// 캐릭터를 없앨 때는 Jolt가 접촉이 끝난 것을 알리지 않으므로 직접 끝냄
		void Forget(int32_t character)
		{
			std::lock_guard lock(m_mutex);
			for (auto it = m_walking.begin(); it != m_walking.end();) {
				if (std::get<0>(it->first) != character) { ++it; continue; }
				End(character, it->second);
				it = m_walking.erase(it);
			}
		}

		// 캐릭터와 물체의 접촉
		void OnContactAdded(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& part, JPH::RVec3Arg place, JPH::Vec3Arg normal, JPH::CharacterContactSettings&) override
		{
			int32_t first = GetShapeId(character->GetUserData()), second = GetShapeId(bodies->GetUserData(body));
			if (!second) return;
			float speed = std::abs((character->GetLinearVelocity() - bodies->GetPointVelocity(body, place)).Dot(normal));
			std::lock_guard lock(m_mutex);
			if (m_walking.emplace(GetWalkKey(first, body, part), second).second) Begin(first, second, speed, ToGlm(JPH::Vec3(place)));
		}
		void OnContactRemoved(const JPH::CharacterVirtual* character, const JPH::BodyID& body, const JPH::SubShapeID& part) override
		{
			int32_t first = GetShapeId(character->GetUserData());
			std::lock_guard lock(m_mutex);
			auto found = m_walking.find(GetWalkKey(first, body, part));
			if (found == m_walking.end()) return;
			End(first, found->second);
			m_walking.erase(found);
		}

		std::vector<Event> Take() { std::lock_guard lock(m_mutex); return std::exchange(m_events, {}); }
		JPH::BodyInterface* bodies = nullptr;

	private:
		using WalkId = std::tuple<int32_t, uint32_t, uint32_t>;
		static WalkId GetWalkKey(int32_t character, const JPH::BodyID& body, const JPH::SubShapeID& part) { return { character, body.GetIndexAndSequenceNumber(), part.GetValue() }; }
		void Begin(int32_t first, int32_t second, float speed, const glm::vec3& place)
		{
			if (first > second) std::swap(first, second);
			if (m_counts[{ first, second }]++ == 0) m_events.push_back({ first, second, true, std::abs(speed), place });
		}
		void End(int32_t first, int32_t second)
		{
			if (first > second) std::swap(first, second);
			auto count = m_counts.find({ first, second });
			if (count == m_counts.end() || --count->second > 0) return;
			m_counts.erase(count);
			m_events.push_back({ first, second, false, 0.0f, glm::vec3(0.0f) });
		}

		std::mutex m_mutex;
		std::map<JPH::SubShapeIDPair, std::pair<int32_t, int32_t>> m_touching;
		std::set<JPH::SubShapeIDPair> m_ended;                   // 끝났다고 알려 왔지만 아직 확인하지 않았거나, 둘 다 잠들어 있는 접촉
		std::map<WalkId, int32_t> m_walking;
		std::map<std::pair<int32_t, int32_t>, int32_t> m_counts; // 두 물체 -> 닿은 면의 수
		std::vector<Event> m_events;
	};
	struct NotSensor final : JPH::BodyFilter { bool ShouldCollideLocked(const JPH::Body& body) const override { return !body.IsSensor(); } };
}

struct Physics::Simulation
{
	LayerNames layers; LayerToBroad layerToBroad; LayerPair layerPair;
	JPH::TempAllocatorImpl memory{ 32 * 1024 * 1024 };
	JPH::JobSystemThreadPool jobs{ JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 2u, 8u)) - 1 };
	Contacts contacts; // system보다 먼저 만들고 나중에 없앰
	JPH::PhysicsSystem system;
	PhysicsQuality quality = PhysicsQuality::Game;
	bool isFineGround = false;
	double step = 1.0 / 60.0, remaining = 0.0;

	// 원점: 시작 지점의 해발 0m, 축: 그 자리의 동·북·위
	World::WorldFrame globe;
	glm::dvec3 origin{ 0.0 };
	glm::dmat3 axes{ 1.0 };
	glm::vec3 ToLocal(const glm::dvec3& ecef) const { return glm::vec3(glm::transpose(axes) * (ecef - origin)); }
	glm::vec3 FromLonLat(const glm::dvec3& lonLat) const { return ToLocal(globe.ToWorld(lonLat)); }
	glm::dvec3 ToLonLat(const glm::vec3& local) const { return globe.ToLonLat(origin + axes * glm::dvec3(local)); }

	std::string tileFile, worldFile;
	std::set<int64_t> groundTiles, buildingTiles; // 이미 넣은 타일
	bool isErrorLogged = false;

	struct Placement { JPH::Vec3 place; JPH::Quat turn; };
	struct Moving { JPH::BodyID id; Placement before, now; bool isSettled = false; }; // 마지막 계산 앞뒤의 위치. isSettled: 멈춘 위치까지 화면에 반영함
	std::map<int32_t, Moving> bodies; // 물체 번호 -> 물체
	struct Walker { JPH::Ref<JPH::CharacterVirtual> body; CharacterInfo info; glm::vec2 wanted{ 0.0f }; float jump = 0.0f; JPH::Vec3 before, now; };
	std::map<int32_t, Walker> walkers;
	float Blend() const { return static_cast<float>(std::clamp(remaining / step, 0.0, 1.0)); } // 마지막 두 계산 사이에서 지금 화면의 위치

	struct Mesh { JPH::VertexList vertices; JPH::IndexedTriangleList triangles; };

	void AddTriangle(Mesh& mesh, uint32_t a, uint32_t b, uint32_t c) const { mesh.triangles.push_back(JPH::IndexedTriangle(a, b, c, 0)); }

	// data: 이 타일이나, 자료가 없어 대신 쓰는 상위 타일(source)의 높이. 없으면 바다
	Mesh MakeTerrain(const World::TileKey& key, const World::TerrainData* data, const World::TileKey& source) const
	{
		const int32_t skip = quality == PhysicsQuality::Precise || isFineGround ? 1 : 2, count = (World::kGridSize - 1) / skip + 1;
		const World::TilePatch patch = globe.MakePatch(key);
		Mesh mesh;
		const double part = std::ldexp(1.0, source.z - key.z), left = key.x * part - source.x, top = key.y * part - source.y;
		mesh.vertices.reserve(static_cast<size_t>(count) * count);
		for (int32_t row = 0; row < count; row++) for (int32_t column = 0; column < count; column++) {
			float height = data ? World::InterpolateHeight(data->tile, left + part * column / (count - 1), top + part * row / (count - 1)) : 0.0f;
			glm::vec3 p = ToLocal(patch.origin + glm::dvec3(patch.GetPosition(static_cast<float>(column) / (count - 1), static_cast<float>(row) / (count - 1), height)));
			mesh.vertices.push_back(JPH::Float3(p.x, p.y, p.z));
		}
		for (int32_t row = 0; row + 1 < count; row++) for (int32_t column = 0; column + 1 < count; column++) { // 화면과 같은 대각선
			uint32_t a = row * count + column, b = a + 1, c = a + count, d = c + 1;
			AddTriangle(mesh, a, c, d); AddTriangle(mesh, a, d, b);
		}
		return mesh;
	}

	Mesh MakeBuildings(const World::TileKey& key, const World::BuildingData& data) const
	{
		const World::TilePatch patch = globe.MakePatch(key);
		const float scale = data.tile.header.range / 32767.0f;
		Mesh mesh;
		for (const World::BuildingVertex& vertex : data.vertices) {
			glm::vec3 p = ToLocal(patch.origin + glm::dvec3(patch.GetPosition(0.5f + vertex.x * scale, 0.5f - vertex.y * scale, World::UnpackHeight(vertex.height))));
			mesh.vertices.push_back(JPH::Float3(p.x, p.y, p.z));
		}
		for (size_t i = 0; i + 2 < data.indices.size(); i += 3) AddTriangle(mesh, data.indices[i], data.indices[i + 1], data.indices[i + 2]);
		return mesh;
	}

	static JPH::ShapeRefC MakeShape(Mesh mesh)
	{
		if (mesh.triangles.empty()) return nullptr;
		JPH::MeshShapeSettings settings(std::move(mesh.vertices), std::move(mesh.triangles)); // 겹친 점과 넓이가 0인 삼각형은 Jolt가 정리
		JPH::Shape::ShapeResult result = settings.Create();
		if (result.HasError()) { World::Log(std::string("충돌 면을 만들지 못함: ") + result.GetError().c_str()); return nullptr; }
		return result.Get();
	}

	// ---- 땅과 건물 넣기 ----
	struct Work { World::TileKey key; bool isGround, isBuilding; };
	struct Ground { std::vector<JPH::ShapeRefC> shapes; std::vector<int64_t> tiles; int32_t triangles = 0; };
	std::future<Ground> loading; // 뒤에서 읽는 중인 땅
	std::set<int64_t> readyTiles; // 실제로 들어간 땅 타일

	std::vector<Work> FindMissingTiles(double longitude, double latitude, double radius, bool hasBuildings)
	{
		const glm::dvec2 center = Geo::LonLatToTile({ longitude, latitude }, World::kTerrainMaxZoom);
		const double tileMeters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(latitude * Geo::kDegToRad) / std::ldexp(1.0, World::kTerrainMaxZoom), reach = radius / tileMeters;
		std::vector<Work> works;
		for (int32_t y = static_cast<int32_t>(std::floor(center.y - reach)); y <= center.y + reach; y++) for (int32_t x = static_cast<int32_t>(std::floor(center.x - reach)); x <= center.x + reach; x++) {
			World::TileKey key{ World::kTerrainMaxZoom, x, y };
			bool isGround = groundTiles.insert(key.GetId()).second, isBuilding = hasBuildings && buildingTiles.insert(key.GetId()).second;
			if (isGround || isBuilding) works.push_back({ key, isGround, isBuilding });
		}
		return works;
	}

	// 타일을 읽어 충돌 면을 만듦. 여러 스레드에서 next를 나눠 가짐
	Ground Load(const std::vector<Work>& works, std::atomic<size_t>& next) const
	{
		Ground result;
		auto loadTerrain = World::MakeTerrainLoader(tileFile, worldFile);
		auto loadBuilding = World::MakeBuildingLoader(tileFile);
		for (size_t i = next++; i < works.size(); i = next++) {
			const World::TileKey key = works[i].key;
			std::vector<Mesh> meshes;
			if (works[i].isGround) {
				World::TileKey source = key;
				auto terrain = loadTerrain(source);
				while (!terrain && source.z > 0 && !World::IsSeaTile(source, !worldFile.empty())) { source = source.GetParent(); terrain = loadTerrain(source); } // 화면처럼 자료가 있는 상위 타일을 씀
				meshes.push_back(MakeTerrain(key, terrain.get(), source));
				result.tiles.push_back(key.GetId());
			}
			if (works[i].isBuilding) if (auto buildings = loadBuilding(key)) meshes.push_back(MakeBuildings(key, *buildings));
			for (Mesh& mesh : meshes) {
				result.triangles += static_cast<int32_t>(mesh.triangles.size());
				if (JPH::ShapeRefC shape = MakeShape(std::move(mesh))) result.shapes.push_back(shape);
			}
		}
		return result;
	}

	void Insert(const Ground& ground)
	{
		JPH::BodyInterface& bodyInterface = system.GetBodyInterface();
		for (const JPH::ShapeRefC& shape : ground.shapes) {
			JPH::BodyCreationSettings settings(shape, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static, kFixed);
			settings.mFriction = 0.7f;
			settings.mEnhancedInternalEdgeRemoval = true; // 삼각형 경계에 걸려 튀지 않게
			bodyInterface.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
		}
		readyTiles.insert(ground.tiles.begin(), ground.tiles.end());
	}

	void StepWalker(Walker& walker)
	{
		JPH::CharacterVirtual& body = *walker.body;
		const float dt = static_cast<float>(step);
		const JPH::Vec3 gravity = system.GetGravity(), up = JPH::Vec3::sAxisZ();
		const float rise = (std::max)((walker.now - walker.before).GetZ() / dt, 0.0f); // 지난 계산에서 실제로 오른 속도
		walker.before = walker.now;
		body.UpdateGroundVelocity(); // 움직이는 물체 위에 서 있으면 함께 움직임
		JPH::Vec3 ground = body.GetGroundVelocity();
		const bool isOnGround = body.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround && body.GetLinearVelocity().GetZ() - ground.GetZ() < 0.1f;
		JPH::Vec3 wanted = body.CancelVelocityTowardsSteepSlopes(JPH::Vec3(walker.wanted.x, walker.wanted.y, 0.0f)); // 가파른 비탈로는 못 올라감
		JPH::Vec3 velocity = isOnGround ? ground : up * (std::min)(body.GetLinearVelocity().GetZ(), rise); // 머리가 막히면 바로 떨어짐
		if (isOnGround && walker.jump > 0.0f) velocity += up * walker.jump;
		walker.jump = 0.0f;
		body.SetLinearVelocity(velocity + gravity * dt + wanted);
		JPH::CharacterVirtual::ExtendedUpdateSettings settings;
		settings.mStickToFloorStepDown = up * -(walker.info.stepHeight + 0.1f); // 내리막과 계단에서 떠오르지 않고 붙어 내려감
		settings.mWalkStairsStepUp = up * walker.info.stepHeight;
		body.ExtendedUpdate(dt, gravity, settings, system.GetDefaultBroadPhaseLayerFilter(kMoving), system.GetDefaultLayerFilter(kMoving), {}, {}, memory);
		walker.now = JPH::Vec3(body.GetPosition());
	}
};

namespace
{
	template <class T> void Read(const JPH::BodyInterface& bodies, const JPH::BodyID& id, T& out)
	{
		JPH::RVec3 place;
		bodies.GetPositionAndRotation(id, place, out.turn);
		out.place = JPH::Vec3(place);
	}
}

Physics::Physics() = default;
Physics::~Physics() { Stop(); }

void Physics::Start(World::WorldScene& scene, double longitude, double latitude, PhysicsQuality quality, bool isFineGround)
{
	Stop();
	PrepareJolt();
	m_simulation = std::make_unique<Simulation>();
	Simulation& s = *m_simulation;
	s.quality = quality; s.isFineGround = isFineGround;
	s.step = quality == PhysicsQuality::Precise ? 1.0 / 240.0 : 1.0 / 60.0;
	s.globe.m_isGlobe = true;
	s.origin = s.globe.ToWorld({ longitude, latitude, 0.0 });
	s.axes = s.globe.GetAxes({ longitude, latitude, 0.0 });
	s.tileFile = scene.GetTileFile(); s.worldFile = scene.GetWorldFile();
	s.system.Init(8192, 0, 16384, 8192, s.layers, s.layerToBroad, s.layerPair);
	s.system.SetGravity(JPH::Vec3(0.0f, 0.0f, -9.80665f));
	s.contacts.bodies = &s.system.GetBodyInterface();
	s.system.SetContactListener(&s.contacts);
	JPH::PhysicsSettings settings;
	if (quality == PhysicsQuality::Precise) { settings.mNumVelocitySteps = 20; settings.mNumPositionSteps = 6; }
	s.system.SetPhysicsSettings(settings);
}

void Physics::Stop()
{
	if (!m_simulation) return;
	if (m_simulation->loading.valid()) m_simulation->loading.wait();
	m_simulation->walkers.clear();
	JPH::BodyIDVector ids;
	m_simulation->system.GetBodies(ids);
	JPH::BodyInterface& bodies = m_simulation->system.GetBodyInterface();
	for (const JPH::BodyID& id : ids) { bodies.RemoveBody(id); bodies.DestroyBody(id); }
	m_simulation.reset();
	m_lastMilliseconds = 0.0;
}

int32_t Physics::AddGround(double longitude, double latitude, double radius, bool hasBuildings)
{
	if (!m_simulation) return 0;
	Simulation& s = *m_simulation;
	if (s.loading.valid()) s.Insert(s.loading.get()); // 뒤에서 읽던 땅이 겹칠 수 있으므로 먼저 넣음
	const std::vector<Simulation::Work> works = s.FindMissingTiles(longitude, latitude, radius, hasBuildings);
	std::atomic<size_t> next{ 0 };
	std::vector<std::future<Simulation::Ground>> workers;
	for (int32_t i = 0; i < 4; i++) workers.push_back(std::async(std::launch::async, [&] { return s.Load(works, next); }));
	int32_t triangles = 0;
	for (auto& worker : workers) { Simulation::Ground ground = worker.get(); triangles += ground.triangles; s.Insert(ground); }
	s.system.OptimizeBroadPhase();
	return triangles;
}

void Physics::ExtendGround(double longitude, double latitude, double radius)
{
	if (!m_simulation || m_simulation->loading.valid()) return; // 하나씩 읽음. 끝나면 다음 프레임에 그때 위치로 다시 확인
	Simulation& s = *m_simulation;
	std::vector<Simulation::Work> works = s.FindMissingTiles(longitude, latitude, radius, true);
	if (works.empty()) return;
	s.loading = std::async(std::launch::async, [&s, works = std::move(works)] { std::atomic<size_t> next{ 0 }; return s.Load(works, next); });
}

bool Physics::HasGround(double longitude, double latitude) const
{
	if (!m_simulation) return false;
	const glm::dvec2 at = glm::floor(Geo::LonLatToTile({ longitude, latitude }, World::kTerrainMaxZoom));
	return m_simulation->readyTiles.count(World::TileKey{ World::kTerrainMaxZoom, static_cast<int32_t>(at.x), static_cast<int32_t>(at.y) }.GetId()) > 0;
}

bool Physics::AddBody(int32_t shapeId, const World::Shape& shape, const BodyInfo& info)
{
	if (!m_simulation) return false;
	Simulation& s = *m_simulation;
	Remove(shapeId); // 같은 물체를 다시 넣으면 새로 만듦
	JPH::ShapeRefC body;
	const glm::vec3 half = shape.size * 0.5f;
	JPH::Quat turn(shape.rotation.x, shape.rotation.y, shape.rotation.z, shape.rotation.w);
	if (shape.kind == World::ShapeKind::Sphere) body = new JPH::SphereShape(half.x);
	else if (shape.kind == World::ShapeKind::Cylinder) { body = new JPH::CylinderShape(half.z, half.x); turn = turn * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), JPH::JPH_PI * 0.5f); } // Jolt의 원기둥은 Y축으로 서 있음
	else body = new JPH::BoxShape(ToJolt(half), (std::min)(0.05f, (std::min)({ half.x, half.y, half.z }) * 0.5f)); // 원뿔은 상자로 계산
	turn = turn.Normalized();
	const JPH::Vec3 place = ToJolt(s.FromLonLat(shape.lonLat));
	// 감지 영역은 움직이지 않아도 깨어 있는 Kinematic으로 만들어야 안에서 멈춘 물체를 나간 것으로 잘못 알리지 않음
	const JPH::EMotionType motion = info.isSensor ? JPH::EMotionType::Kinematic : info.isFixed ? JPH::EMotionType::Static : JPH::EMotionType::Dynamic;
	const bool isStill = info.isFixed && !info.isSensor;
	JPH::BodyCreationSettings settings(body, JPH::RVec3(place), turn, motion, isStill ? kFixed : kMoving);
	settings.mUserData = static_cast<uint32_t>(shapeId) | (info.isGroundReported ? kReportGround : 0);
	settings.mIsSensor = info.isSensor;
	settings.mFriction = info.friction; settings.mRestitution = info.bounce;
	settings.mLinearDamping = info.linearDamping; settings.mAngularDamping = info.angularDamping;
	if (!info.isSensor) settings.mLinearVelocity = ToJolt(info.velocity);
	settings.mMaxLinearVelocity = 500.0f;
	settings.mEnhancedInternalEdgeRemoval = true;
	settings.mMotionQuality = s.quality == PhysicsQuality::Precise ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
	if (motion == JPH::EMotionType::Dynamic) { settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia; settings.mMassPropertiesOverride.mMass = info.mass; }
	JPH::BodyID id = s.system.GetBodyInterface().CreateAndAddBody(settings, isStill ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
	if (id.IsInvalid()) return false;
	s.bodies[shapeId] = { id, { place, turn }, { place, turn }, isStill || info.isSensor };
	return true;
}

void Physics::Remove(int32_t shapeId)
{
	if (!m_simulation) return;
	if (m_simulation->walkers.erase(shapeId)) m_simulation->contacts.Forget(shapeId);
	auto found = m_simulation->bodies.find(shapeId);
	if (found == m_simulation->bodies.end()) return;
	JPH::BodyInterface& bodies = m_simulation->system.GetBodyInterface();
	bodies.RemoveBody(found->second.id); bodies.DestroyBody(found->second.id);
	m_simulation->bodies.erase(found);
	m_simulation->contacts.Settle();
}

void Physics::Push(int32_t shapeId, const glm::vec3& velocityChange)
{
	if (!m_simulation) return;
	auto found = m_simulation->bodies.find(shapeId);
	if (found != m_simulation->bodies.end()) m_simulation->system.GetBodyInterface().AddLinearVelocity(found->second.id, ToJolt(velocityChange));
}

glm::vec3 Physics::GetVelocity(int32_t shapeId) const
{
	if (!m_simulation) return glm::vec3(0.0f);
	auto found = m_simulation->bodies.find(shapeId);
	return found == m_simulation->bodies.end() ? glm::vec3(0.0f) : ToGlm(m_simulation->system.GetBodyInterface().GetLinearVelocity(found->second.id));
}

bool Physics::IsMoving(int32_t shapeId) const
{
	if (!m_simulation) return false;
	auto found = m_simulation->bodies.find(shapeId);
	return found != m_simulation->bodies.end() && m_simulation->system.GetBodyInterface().IsActive(found->second.id);
}

void Physics::Update(double seconds, World::Objects& objects)
{
	if (!m_simulation) return;
	Simulation& s = *m_simulation;
	if (s.loading.valid() && s.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) s.Insert(s.loading.get());
	JPH::BodyInterface& bodies = s.system.GetBodyInterface();
	const bool isBusy = s.system.GetNumActiveBodies(JPH::EBodyType::RigidBody) > 0 || !s.walkers.empty();
	if (!isBusy && std::all_of(s.bodies.begin(), s.bodies.end(), [](const auto& body) { return body.second.isSettled; })) { s.remaining = 0.0; return; }

	auto start = std::chrono::steady_clock::now();
	const bool isStepping = s.remaining + seconds >= s.step;
	for (s.remaining += seconds; s.remaining >= s.step; s.remaining -= s.step) { // 화면이 느려져도 계산 간격은 일정하게
		const bool isLast = s.remaining < 2.0 * s.step;
		if (isLast) for (auto& [shapeId, body] : s.bodies) if (!body.isSettled || bodies.IsActive(body.id)) Read(bodies, body.id, body.before);
		JPH::EPhysicsUpdateError error = s.system.Update(static_cast<float>(s.step), 1, &s.memory, &s.jobs);
		s.contacts.Settle();
		if (error != JPH::EPhysicsUpdateError::None && !s.isErrorLogged) { s.isErrorLogged = true; World::Log("물리: 한꺼번에 맞닿은 물체가 너무 많아 일부 충돌을 계산하지 못함"); }
		for (auto& [shapeId, walker] : s.walkers) s.StepWalker(walker);
		if (isLast) for (auto& [shapeId, body] : s.bodies) {
			bool isActive = bodies.IsActive(body.id);
			if (body.isSettled && !isActive) continue;
			Read(bodies, body.id, body.now);
			body.isSettled = false;
		}
	}
	if (isStepping) m_lastMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

	// 화면 주기와 계산 간격이 다르면 끊겨 보이므로 마지막 두 계산 사이의 위치를 보여 줌
	const float blend = s.Blend();
	for (auto& [shapeId, body] : s.bodies) {
		if (body.isSettled) continue;
		const bool isActive = bodies.IsActive(body.id);
		World::Shape* shape = objects.GetShape(shapeId);
		if (!shape) continue;
		if (body.now.place.GetZ() < -1000.0f) { bodies.DeactivateBody(body.id); body.isSettled = true; continue; } // 땅이 없는 곳으로 떨어진 물체는 멈춤
		JPH::Vec3 place = isActive ? body.before.place + (body.now.place - body.before.place) * blend : body.now.place;
		JPH::Quat turn = isActive ? body.before.turn.SLERP(body.now.turn, blend).Normalized() : body.now.turn;
		if (shape->kind == World::ShapeKind::Cylinder) turn = turn * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), -JPH::JPH_PI * 0.5f);
		shape->lonLat = s.ToLonLat(ToGlm(place));
		shape->rotation = glm::quat(turn.GetW(), turn.GetX(), turn.GetY(), turn.GetZ());
		body.isSettled = !isActive;
	}
	for (auto& [shapeId, walker] : s.walkers) if (World::Shape* shape = objects.GetShape(shapeId)) {
		JPH::Vec3 feet = walker.before + (walker.now - walker.before) * blend;
		shape->lonLat = s.ToLonLat(ToGlm(feet) + glm::vec3(0.0f, 0.0f, walker.info.height * 0.5f));
	}
}

std::vector<ContactEvent> Physics::TakeContacts()
{
	std::vector<ContactEvent> events;
	if (!m_simulation) return events;
	for (const Contacts::Event& event : m_simulation->contacts.Take()) events.push_back({ event.first, event.second, event.isBegin, event.speed, event.isBegin ? m_simulation->ToLonLat(event.place) : glm::dvec3(0.0) });
	return events;
}

double Physics::Raycast(const glm::dvec3& from, const glm::dvec3& to) const
{
	if (!m_simulation) return 1.0;
	const Simulation& s = *m_simulation;
	const glm::vec3 start = s.FromLonLat(from), end = s.FromLonLat(to);
	JPH::RRayCast ray{ JPH::RVec3(ToJolt(start)), ToJolt(end - start) };
	JPH::RayCastResult hit;
	return s.system.GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, NotSensor()) ? hit.mFraction : 1.0;
}

bool Physics::AddCharacter(int32_t shapeId, const glm::dvec3& feet, const CharacterInfo& info)
{
	if (!m_simulation || info.radius <= 0.0f || info.height <= info.radius * 2.0f) return false;
	Simulation& s = *m_simulation;
	Remove(shapeId);
	// 발이 원점이 되도록 Y축으로 선 캡슐을 세워 올림
	JPH::RefConst<JPH::Shape> capsule = new JPH::CapsuleShape(info.height * 0.5f - info.radius, info.radius);
	JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
	settings->mShape = new JPH::RotatedTranslatedShape(JPH::Vec3(0.0f, 0.0f, info.height * 0.5f), JPH::Quat::sRotation(JPH::Vec3::sAxisX(), JPH::JPH_PI * 0.5f), capsule);
	settings->mUp = JPH::Vec3::sAxisZ();
	settings->mSupportingVolume = JPH::Plane(JPH::Vec3::sAxisZ(), -info.radius); // 아래쪽 둥근 면에 닿은 것만 딛고 선 것으로 봄
	settings->mMaxSlopeAngle = JPH::DegreesToRadians(info.maxSlope);
	settings->mMass = info.mass;
	settings->mMaxStrength = info.pushForce;
	settings->mEnhancedInternalEdgeRemoval = true;
	Simulation::Walker walker;
	walker.info = info;
	walker.before = walker.now = ToJolt(s.FromLonLat(feet));
	walker.body = new JPH::CharacterVirtual(settings, JPH::RVec3(walker.now), JPH::Quat::sIdentity(), static_cast<uint32_t>(shapeId), &s.system);
	walker.body->SetListener(&s.contacts);
	s.walkers[shapeId] = walker;
	return true;
}

void Physics::MoveCharacter(int32_t shapeId, const glm::vec2& velocity)
{
	if (!m_simulation) return;
	auto found = m_simulation->walkers.find(shapeId);
	if (found != m_simulation->walkers.end()) found->second.wanted = velocity;
}

bool Physics::Jump(int32_t shapeId, float speed)
{
	if (!m_simulation) return false;
	auto found = m_simulation->walkers.find(shapeId);
	if (found == m_simulation->walkers.end() || found->second.body->GetGroundState() != JPH::CharacterBase::EGroundState::OnGround) return false;
	found->second.jump = speed;
	return true;
}

void Physics::PlaceCharacter(int32_t shapeId, const glm::dvec3& feet)
{
	if (!m_simulation) return;
	Simulation& s = *m_simulation;
	auto found = s.walkers.find(shapeId);
	if (found == s.walkers.end()) return;
	Simulation::Walker& walker = found->second;
	walker.before = walker.now = ToJolt(s.FromLonLat(feet));
	walker.body->SetPosition(JPH::RVec3(walker.now));
	walker.body->SetLinearVelocity(JPH::Vec3::sZero());
	walker.body->RefreshContacts(s.system.GetDefaultBroadPhaseLayerFilter(kMoving), s.system.GetDefaultLayerFilter(kMoving), {}, {}, s.memory);
}

CharacterState Physics::GetCharacter(int32_t shapeId) const
{
	CharacterState state;
	if (!m_simulation) return state;
	auto found = m_simulation->walkers.find(shapeId);
	if (found == m_simulation->walkers.end()) return state;
	const Simulation::Walker& walker = found->second;
	state.feet = m_simulation->ToLonLat(ToGlm(walker.before + (walker.now - walker.before) * m_simulation->Blend()));
	state.velocity = ToGlm(walker.now - walker.before) / static_cast<float>(m_simulation->step); // 벽에 막힌 만큼 뺀 실제 속도
	state.isOnGround = walker.body->GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
	return state;
}
