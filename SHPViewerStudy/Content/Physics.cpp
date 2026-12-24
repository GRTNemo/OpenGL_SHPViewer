#include <pch.h>
#include <chrono>
#include <future>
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
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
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
}

struct Physics::Simulation
{
	LayerNames layers; LayerToBroad layerToBroad; LayerPair layerPair;
	JPH::TempAllocatorImpl memory{ 32 * 1024 * 1024 };
	JPH::JobSystemThreadPool jobs{ JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 2u, 8u)) - 1 };
	JPH::PhysicsSystem system;
	PhysicsQuality quality = PhysicsQuality::Game;
	double step = 1.0 / 60.0, remaining = 0.0;

	// 원점: 시작 지점의 해발 0m, 축: 그 자리의 동·북·위
	World::WorldFrame globe;
	glm::dvec3 origin{ 0.0 };
	glm::dmat3 axes{ 1.0 };
	glm::vec3 ToLocal(const glm::dvec3& ecef) const { return glm::vec3(glm::transpose(axes) * (ecef - origin)); }

	std::string tileFile, worldFile;
	std::set<int64_t> groundTiles, buildingTiles; // 이미 넣은 타일
	bool isErrorLogged = false;
	std::map<int32_t, JPH::BodyID> bodies; // 물체 번호 -> Jolt 번호
	struct Mesh { JPH::VertexList vertices; JPH::IndexedTriangleList triangles; };

	void AddTriangle(Mesh& mesh, uint32_t a, uint32_t b, uint32_t c) const { mesh.triangles.push_back(JPH::IndexedTriangle(a, b, c, 0)); }

	// data: 이 타일이나, 자료가 없어 대신 쓰는 상위 타일(source)의 높이. 없으면 바다
	Mesh MakeTerrain(const World::TileKey& key, const World::TerrainData* data, const World::TileKey& source) const
	{
		const int32_t skip = quality == PhysicsQuality::Precise ? 1 : 2, count = (World::kGridSize - 1) / skip + 1;
		const World::TilePatch patch = globe.MakePatch(key);
		Mesh mesh;
		const double part = std::ldexp(1.0, source.z - key.z), left = key.x * part - source.x, top = key.y * part - source.y;
		mesh.vertices.reserve(static_cast<size_t>(count) * count);
		for (int32_t row = 0; row < count; row++) for (int32_t column = 0; column < count; column++) {
			float height = data ? World::InterpolateHeight(data->tile, left + part * column / (count - 1), top + part * row / (count - 1)) : 0.0f;
			glm::vec3 p = ToLocal(patch.origin + glm::dvec3(patch.At(static_cast<float>(column) / (count - 1), static_cast<float>(row) / (count - 1), height)));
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
			glm::vec3 p = ToLocal(patch.origin + glm::dvec3(patch.At(0.5f + vertex.x * scale, 0.5f - vertex.y * scale, World::UnpackHeight(vertex.height))));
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
};

Physics::Physics() = default;
Physics::~Physics() { Stop(); }

void Physics::Start(World::WorldScene& scene, double lon, double lat, PhysicsQuality quality)
{
	Stop();
	PrepareJolt();
	m_simulation = std::make_unique<Simulation>();
	Simulation& s = *m_simulation;
	s.quality = quality;
	s.step = quality == PhysicsQuality::Precise ? 1.0 / 240.0 : 1.0 / 60.0;
	s.globe.isGlobe = true;
	s.origin = s.globe.ToWorld({ lon, lat, 0.0 });
	s.axes = s.globe.Axes({ lon, lat, 0.0 });
	s.tileFile = scene.TileFile(); s.worldFile = scene.WorldFile();
	s.system.Init(8192, 0, 16384, 8192, s.layers, s.layerToBroad, s.layerPair);
	s.system.SetGravity(JPH::Vec3(0.0f, 0.0f, -9.80665f));
	JPH::PhysicsSettings settings;
	if (quality == PhysicsQuality::Precise) { settings.mNumVelocitySteps = 20; settings.mNumPositionSteps = 6; }
	s.system.SetPhysicsSettings(settings);
}

void Physics::Stop()
{
	if (!m_simulation) return;
	JPH::BodyIDVector ids;
	m_simulation->system.GetBodies(ids);
	JPH::BodyInterface& bodies = m_simulation->system.GetBodyInterface();
	for (const JPH::BodyID& id : ids) { bodies.RemoveBody(id); bodies.DestroyBody(id); }
	m_simulation.reset();
	lastMilliseconds = 0.0;
}

int32_t Physics::AddGround(double lon, double lat, double radius, bool hasBuildings)
{
	if (!m_simulation) return 0;
	Simulation& s = *m_simulation;
	const glm::dvec2 center = Geo::LonLatToTile({ lon, lat }, World::kTerrainMaxZoom);
	const double tileMeters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(lat * Geo::kDegToRad) / std::ldexp(1.0, World::kTerrainMaxZoom), reach = radius / tileMeters;
	struct Work { World::TileKey key; bool isGround, isBuilding; };
	std::vector<Work> works;
	for (int32_t y = static_cast<int32_t>(std::floor(center.y - reach)); y <= center.y + reach; y++) for (int32_t x = static_cast<int32_t>(std::floor(center.x - reach)); x <= center.x + reach; x++) {
		World::TileKey key{ World::kTerrainMaxZoom, x, y };
		bool isGround = s.groundTiles.insert(key.Id()).second, isBuilding = hasBuildings && s.buildingTiles.insert(key.Id()).second;
		if (isGround || isBuilding) works.push_back({ key, isGround, isBuilding });
	}
	// 타일을 나눠 읽고 충돌 면을 만드는 일은 여러 스레드에서, 추가는 여기서
	struct Result { std::vector<JPH::ShapeRefC> shapes; int32_t triangles = 0; };
	std::atomic<size_t> next{ 0 };
	auto work = [&]() {
		Result result;
		auto loadTerrain = World::MakeTerrainLoader(s.tileFile, s.worldFile);
		auto loadBuilding = World::MakeBuildingLoader(s.tileFile);
		for (size_t i = next++; i < works.size(); i = next++) {
			const World::TileKey key = works[i].key;
			std::vector<Simulation::Mesh> meshes;
			if (works[i].isGround) {
				World::TileKey source = key;
				auto terrain = loadTerrain(source);
				while (!terrain && source.z > 0 && !World::IsSeaTile(source, !s.worldFile.empty())) { source = source.Parent(); terrain = loadTerrain(source); } // 화면처럼 자료가 있는 상위 타일을 씀
				meshes.push_back(s.MakeTerrain(key, terrain.get(), source));
			}
			if (works[i].isBuilding) if (auto buildings = loadBuilding(key)) meshes.push_back(s.MakeBuildings(key, *buildings));
			for (Simulation::Mesh& mesh : meshes) {
				result.triangles += static_cast<int32_t>(mesh.triangles.size());
				if (JPH::ShapeRefC shape = Simulation::MakeShape(std::move(mesh))) result.shapes.push_back(shape);
			}
		}
		return result;
	};
	std::vector<std::future<Result>> workers;
	for (int32_t i = 0; i < 4; i++) workers.push_back(std::async(std::launch::async, work));
	int32_t triangles = 0;
	JPH::BodyInterface& bodies = s.system.GetBodyInterface();
	for (auto& worker : workers) {
		Result result = worker.get();
		triangles += result.triangles;
		for (const JPH::ShapeRefC& shape : result.shapes) {
			JPH::BodyCreationSettings settings(shape, JPH::RVec3::sZero(), JPH::Quat::sIdentity(), JPH::EMotionType::Static, kFixed);
			settings.mFriction = 0.7f;
			settings.mEnhancedInternalEdgeRemoval = true; // 삼각형 경계에 걸려 튀지 않게
			bodies.CreateAndAddBody(settings, JPH::EActivation::DontActivate);
		}
	}
	s.system.OptimizeBroadPhase();
	return triangles;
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
	const glm::vec3 place = s.ToLocal(s.globe.ToWorld(shape.lonLat));
	JPH::BodyCreationSettings settings(body, JPH::RVec3(ToJolt(place)), turn.Normalized(), info.isFixed ? JPH::EMotionType::Static : JPH::EMotionType::Dynamic, info.isFixed ? kFixed : kMoving);
	settings.mFriction = info.friction; settings.mRestitution = info.bounce;
	settings.mLinearDamping = info.linearDamping; settings.mAngularDamping = info.angularDamping;
	settings.mLinearVelocity = ToJolt(info.velocity);
	settings.mMaxLinearVelocity = 500.0f;
	settings.mEnhancedInternalEdgeRemoval = true;
	settings.mMotionQuality = s.quality == PhysicsQuality::Precise ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
	if (!info.isFixed) { settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia; settings.mMassPropertiesOverride.mMass = info.mass; }
	JPH::BodyID id = s.system.GetBodyInterface().CreateAndAddBody(settings, info.isFixed ? JPH::EActivation::DontActivate : JPH::EActivation::Activate);
	if (id.IsInvalid()) return false;
	s.bodies[shapeId] = id;
	return true;
}

void Physics::Remove(int32_t shapeId)
{
	if (!m_simulation) return;
	auto found = m_simulation->bodies.find(shapeId);
	if (found == m_simulation->bodies.end()) return;
	JPH::BodyInterface& bodies = m_simulation->system.GetBodyInterface();
	bodies.RemoveBody(found->second); bodies.DestroyBody(found->second);
	m_simulation->bodies.erase(found);
}

void Physics::Push(int32_t shapeId, const glm::vec3& velocityChange)
{
	if (!m_simulation) return;
	auto found = m_simulation->bodies.find(shapeId);
	if (found != m_simulation->bodies.end()) m_simulation->system.GetBodyInterface().AddLinearVelocity(found->second, ToJolt(velocityChange));
}

glm::vec3 Physics::Velocity(int32_t shapeId) const
{
	if (!m_simulation) return glm::vec3(0.0f);
	auto found = m_simulation->bodies.find(shapeId);
	return found == m_simulation->bodies.end() ? glm::vec3(0.0f) : ToGlm(m_simulation->system.GetBodyInterface().GetLinearVelocity(found->second));
}

bool Physics::IsMoving(int32_t shapeId) const
{
	if (!m_simulation) return false;
	auto found = m_simulation->bodies.find(shapeId);
	return found != m_simulation->bodies.end() && m_simulation->system.GetBodyInterface().IsActive(found->second);
}

void Physics::Update(double seconds, World::Objects& objects)
{
	if (!m_simulation) return;
	Simulation& s = *m_simulation;
	if (!s.system.GetNumActiveBodies(JPH::EBodyType::RigidBody)) return;
	auto start = std::chrono::steady_clock::now();
	for (s.remaining += seconds; s.remaining >= s.step; s.remaining -= s.step) { // 화면이 느려져도 계산 간격은 일정하게
		JPH::EPhysicsUpdateError error = s.system.Update(static_cast<float>(s.step), 1, &s.memory, &s.jobs);
		if (error != JPH::EPhysicsUpdateError::None && !s.isErrorLogged) { s.isErrorLogged = true; World::Log("물리: 한꺼번에 맞닿은 물체가 너무 많아 일부 충돌을 계산하지 못함"); }
	}
	lastMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

	JPH::BodyInterface& bodies = s.system.GetBodyInterface();
	for (const auto& [shapeId, id] : s.bodies) {
		if (!bodies.IsActive(id)) continue;
		World::Shape* shape = objects.GetShape(shapeId);
		if (!shape) continue;
		JPH::RVec3 place; JPH::Quat turn;
		bodies.GetPositionAndRotation(id, place, turn);
		if (place.GetZ() < -1000.0f) { bodies.DeactivateBody(id); continue; } // 땅이 없는 곳으로 떨어진 물체는 멈춤
		if (shape->kind == World::ShapeKind::Cylinder) turn = turn * JPH::Quat::sRotation(JPH::Vec3::sAxisX(), -JPH::JPH_PI * 0.5f);
		shape->lonLat = s.globe.ToLonLat(s.origin + s.axes * glm::dvec3(ToGlm(JPH::Vec3(place))));
		shape->rotation = glm::quat(turn.GetW(), turn.GetX(), turn.GetY(), turn.GetZ());
	}
}
