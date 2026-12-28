#include <pch.h>
#include "World/WorldScene.h"
#include "World/Sunlight.h"
#include "PerfStats.h"
#include <EGL/egl.h>
#include <filesystem>
#include <limits>
#include <glm/gtc/matrix_transform.hpp>

namespace World
{
	namespace
	{
		constexpr int32_t kShadowSize       = 2048;
		constexpr int32_t kImageMaxZoom     = 19;                    // 가장 자세한 지도 그림
		constexpr double  kUploadBudgetMs   = 4.0;                   // 한 프레임에 GPU로 올리는 데 쓰는 시간
		constexpr int64_t kImageBudget      = 320ll << 20, kBuildingBudget = 512ll << 20;
		constexpr size_t  kTerrainBudget    = 1500;                  // 장
		constexpr float   kBuildingRange[4] = { 24000.0f, 11000.0f, 5500.0f, 2600.0f }; // 줌 12~15 건물 타일을 그리는 거리
		constexpr float   kCasterDistance   = 2500.0f;               // 화면 밖에서 그림자를 드리울 수 있는 거리

		typedef void (GL_APIENTRY* ClipControl)(GLenum origin, GLenum depth);
		ClipControl s_clipControl = nullptr;
		constexpr GLenum kLowerLeft = 0x8CA1, kNegativeOneToOne = 0x935E, kZeroToOne = 0x935F;

		double GetNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
	}

	bool WorldScene::Initialize(const std::wstring& tileFile, const std::wstring& worldFile, const std::wstring& apiKey)
	{
		auto check = [](const std::wstring& path) { // 쓸 수 있는 타일 파일이면 UTF-8 경로, 아니면 빈 글자
			if (path.empty() || !std::filesystem::exists(path)) return std::string();
			std::u8string utf8 = std::filesystem::absolute(path).u8string(); // 작업 폴더가 바뀌어도 찾을 수 있게 전체 경로로 기억
			std::string text(reinterpret_cast<const char*>(utf8.data()), utf8.size());
			if (HasTiles(text)) return text;
			Log("타일 파일을 읽을 수 없음: " + text);
			return std::string();
		};
		m_tileFile = check(tileFile);
		if (m_tileFile.empty()) return false;
		m_worldFile = check(worldFile);
		m_apiKey = apiKey;

		if (HasExtension("GL_EXT_clip_control")) s_clipControl = reinterpret_cast<ClipControl>(eglGetProcAddress("glClipControlEXT"));
		m_isReversedZ = s_clipControl != nullptr;
		Log(std::string("GPU: ") + reinterpret_cast<const char*>(glGetString(GL_RENDERER)) + (m_isReversedZ ? " / 거꾸로 된 깊이 사용" : " / 일반 깊이 사용"));

		bool isOk = m_terrainProgram.Create("terrain.vert", "terrain.frag") && m_buildingProgram.Create("building.vert", "building.frag")
			&& m_terrainShadow.Create("terrain.vert", "empty.frag", "#define SHADOW\n") && m_buildingShadow.Create("building.vert", "empty.frag", "#define SHADOW\n")
			&& m_skyProgram.Create("sky.vert", "sky.frag") && m_selectProgram.Create("select.vert", "select.frag") && m_poleProgram.Create("pole.vert", "terrain.frag")
			&& m_ambientProgram.Create("screen.vert", "ao.frag") && m_ambientApply.Create("screen.vert", "ao_apply.frag") && m_objects.Create();
		if (!isOk) return false;

		glGenBuffers(1, &m_uniformBuffer);
		glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffer);
		glBufferData(GL_UNIFORM_BUFFER, sizeof(FrameUniforms), nullptr, GL_DYNAMIC_DRAW);
		glGenVertexArrays(1, &m_emptyVao);

		auto makeTexture = [](GLuint& texture, GLenum internalFormat, int32_t size, GLenum format, GLenum type, const void* data) {
			glGenTextures(1, &texture);
			glBindTexture(GL_TEXTURE_2D, texture);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, size, size, 0, format, type, data);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		};
		const uint32_t white = 0xFFFFFFFF; const uint8_t flat[2] = { 128, 128 };
		std::vector<uint16_t> sea(kGridStride * kGridStride, PackHeight(0.0f));
		makeTexture(m_whiteTexture, GL_RGBA8, 1, GL_RGBA, GL_UNSIGNED_BYTE, &white);
		makeTexture(m_seaNormals, GL_RG8, 1, GL_RG, GL_UNSIGNED_BYTE, flat);
		makeTexture(m_seaHeights, GL_R16UI, kGridStride, GL_RED_INTEGER, GL_UNSIGNED_SHORT, sea.data());

		glGenTextures(1, &m_shadowMap);
		glBindTexture(GL_TEXTURE_2D_ARRAY, m_shadowMap);
		glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT32F, kShadowSize, kShadowSize, kCascadeCount);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
		glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
		glGenFramebuffers(1, &m_shadowTarget);

		m_heights.Initialize(m_tileFile, m_worldFile);
		CreateGrids();
		CreatePoles();
		m_downloads = std::make_shared<Downloads>();
		m_terrainQueue.Start(3, [this] { return MakeTerrainLoader(m_tileFile, m_worldFile); });
		m_buildingQueue.Start(3, [this] { return MakeBuildingLoader(m_tileFile); });
		m_imageQueue.Start(8, [this] { return MakeImageLoader(m_apiKey, m_worldFile, m_downloads); });
		m_isReady = true;
		return true;
	}

	void WorldScene::ReloadBuildings()
	{
		if (!m_isReady) return;
		Select({});
		m_buildingQueue.Stop(); m_factsQueue.Stop();
		for (auto& [id, entry] : m_buildings) Release(entry);
		m_buildings.clear(); m_buildingBytes = 0;
		m_buildingQueue.Start(3, [this] { return MakeBuildingLoader(m_tileFile); });
		SetFactsReader(m_factsReader);
		ReDraw();
	}

	void WorldScene::SetFactsReader(FactsReader read)
	{
		m_factsQueue.Stop();
		m_factsReader = std::move(read);
		if (m_factsReader) m_factsQueue.Start(4, [this] { return MakeFactsLoader(m_tileFile, m_factsReader); });
	}

	void WorldScene::Release(BuildingEntry& entry)
	{
		glDeleteVertexArrays(1, &entry.vao); glDeleteBuffers(1, &entry.vertexBuffer); glDeleteBuffers(1, &entry.indexBuffer); glDeleteTextures(1, &entry.styles);
	}

	void WorldScene::Shutdown()
	{
		if (!m_isReady) return;
		m_isReady = false;
		m_downloads->Cancel(); // 응답을 기다리느라 창이 늦게 닫히지 않게 함
		m_terrainQueue.Stop(); m_buildingQueue.Stop(); m_imageQueue.Stop(); m_factsQueue.Stop();
		for (auto& [id, entry] : m_terrain)   { glDeleteTextures(1, &entry.heights); glDeleteTextures(1, &entry.normals); }
		for (auto& [id, entry] : m_buildings) Release(entry);
		for (auto& [id, entry] : m_images)    glDeleteTextures(1, &entry.texture);
		m_terrain.clear(); m_buildings.clear(); m_images.clear(); m_patches.clear();
		for (Grid& grid : m_grids) { glDeleteVertexArrays(1, &grid.vao); glDeleteBuffers(1, &grid.vertexBuffer); glDeleteBuffers(1, &grid.indexBuffer); }
		m_objects.Destroy();
		for (Pole& pole : m_poles) { glDeleteVertexArrays(1, &pole.vao); glDeleteBuffers(2, pole.buffers); glDeleteTextures(1, &pole.texture); pole = Pole(); }
		const GLuint textures[] = { m_whiteTexture, m_seaHeights, m_seaNormals, m_resolveColor, m_shadowMap, m_depthMap, m_ambientMap };
		const GLuint targets[]  = { m_sceneTarget, m_resolveTarget, m_shadowTarget, m_depthTarget, m_ambientTarget };
		const GLuint renderbuffers[] = { m_sceneColor, m_sceneDepth };
		const GLuint buffers[] = { m_uniformBuffer, m_selectBuffer };
		const GLuint vaos[] = { m_emptyVao, m_selectVao };
		glDeleteTextures(7, textures); glDeleteFramebuffers(5, targets); glDeleteRenderbuffers(2, renderbuffers); glDeleteBuffers(2, buffers); glDeleteVertexArrays(2, vaos);
		for (Program* program : { &m_terrainProgram, &m_buildingProgram, &m_terrainShadow, &m_buildingShadow, &m_skyProgram, &m_selectProgram, &m_poleProgram, &m_ambientProgram, &m_ambientApply }) program->Destroy();
	}

	void WorldScene::ApplySettings()
	{
		if (m_frame.m_isGlobe != m_settings.isGlobe) {
			m_frame.m_isGlobe = m_settings.isGlobe;
			m_patches.clear();
			m_visibleBuildings.clear(); m_visibleTerrain.clear();
			bool isOutside = m_camera.m_longitude < 113.0 || m_camera.m_longitude > 145.0 || m_camera.m_latitude < 23.0 || m_camera.m_latitude > 48.0;
			if (!m_frame.m_isGlobe && isOutside) { // 평면 지도는 한국 둘레만 있으므로 밖이면 한국으로
				m_camera.m_longitude = 127.8; m_camera.m_latitude = 36.0; m_camera.m_height = 900000.0; m_camera.m_heading = m_camera.m_tilt = 0.0;
			}
		}
		if (!m_frame.m_isGlobe) m_camera.m_height = (std::min)(m_camera.m_height, 2.0e6);
		m_camera.Update(m_frame);
		ReDraw();
	}

	// 한 변이 1, 2, 4 ... 64칸인 격자와 옆 타일과의 틈을 가리는 치마
	void WorldScene::CreateGrids()
	{
		for (int32_t level = 0; level < 7; level++) {
			const int32_t cells = 1 << level, side = cells + 1;
			std::vector<glm::vec3> vertices; std::vector<uint16_t> indices;
			for (int32_t y = 0; y < side; y++) for (int32_t x = 0; x < side; x++) vertices.push_back({ static_cast<float>(x) / cells, static_cast<float>(y) / cells, 0.0f });
			auto add = [&](int32_t a, int32_t b, int32_t c) { for (int32_t i : { a, b, c }) indices.push_back(static_cast<uint16_t>(i)); };
			for (int32_t y = 0; y < cells; y++) for (int32_t x = 0; x < cells; x++) {
				int32_t a = y * side + x, b = a + 1, c = a + side, d = c + 1; // 대각선은 왼쪽 위(a) - 오른쪽 아래(d)
				add(a, c, d); add(a, d, b);
			}
			auto skirt = [&](int32_t first, int32_t step) {
				for (int32_t i = 0; i < side; i++) { glm::vec3 v = vertices[first + i * step]; v.z = 1.0f; vertices.push_back(v); }
				int32_t low = static_cast<int32_t>(vertices.size()) - side;
				for (int32_t i = 0; i < cells; i++) {
					int32_t a = first + i * step, b = first + (i + 1) * step;
					add(a, low + i, low + i + 1); add(a, low + i + 1, b);
				}
			};
			skirt(side * cells, 1);          // 남쪽 (서 -> 동)
			skirt(side * side - 1, -side);   // 동쪽 (남 -> 북)
			skirt(cells, -1);                // 북쪽 (동 -> 서)
			skirt(0, side);                  // 서쪽 (북 -> 남)
			Grid& grid = m_grids[level];
			grid.indexCount = static_cast<int32_t>(indices.size());
			glGenVertexArrays(1, &grid.vao); glBindVertexArray(grid.vao);
			glGenBuffers(1, &grid.vertexBuffer); glBindBuffer(GL_ARRAY_BUFFER, grid.vertexBuffer);
			glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(glm::vec3), vertices.data(), GL_STATIC_DRAW);
			glGenBuffers(1, &grid.indexBuffer); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, grid.indexBuffer);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * 2, indices.data(), GL_STATIC_DRAW);
			glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
		}
		glBindVertexArray(0);
	}

#pragma region 타일 읽기와 메모리

	// 읽기가 끝난 타일을 GPU로 올린다. 한 프레임에 정해진 시간만 써서 화면이 끊기지 않게 함
	void WorldScene::ReceiveTiles()
	{
		const double end = GetNow() + kUploadBudgetMs / 1000.0;
		TileKey key;
		std::unique_ptr<TerrainData> terrain;
		while (GetNow() < end && m_terrainQueue.TakeResult(key, terrain)) {
			TerrainEntry& entry = m_terrain[key.GetId()];
			entry.used = m_frameNumber;
			m_needRedraw = true;
			if (!terrain) continue; // 바다처럼 파일에 없는 타일
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			auto upload = [](GLuint& texture, GLenum internalFormat, int32_t size, GLenum format, GLenum type, GLint filter, const void* data) {
				glGenTextures(1, &texture);
				glBindTexture(GL_TEXTURE_2D, texture);
				glTexStorage2D(GL_TEXTURE_2D, 1, internalFormat, size, size);
				glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, size, size, format, type, data);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			};
			upload(entry.heights, GL_R16UI, kGridStride, GL_RED_INTEGER, GL_UNSIGNED_SHORT, GL_NEAREST, terrain->tile.heights.data());
			upload(entry.normals, GL_RG8, kGridSize, GL_RG, GL_UNSIGNED_BYTE, GL_LINEAR, terrain->normals.data());
			terrain->normals = {};
			entry.data = std::move(terrain);
		}

		std::unique_ptr<BuildingData> building;
		while (GetNow() < end && m_buildingQueue.TakeResult(key, building)) {
			BuildingEntry& entry = m_buildings[key.GetId()];
			entry.used = m_frameNumber;
			m_needRedraw = true;
			if (!building || building->indices.empty()) continue;
			entry.indexCount = static_cast<int32_t>(building->indices.size());
			glGenVertexArrays(1, &entry.vao); glBindVertexArray(entry.vao);
			glGenBuffers(1, &entry.vertexBuffer); glBindBuffer(GL_ARRAY_BUFFER, entry.vertexBuffer);
			glBufferData(GL_ARRAY_BUFFER, building->vertices.size() * sizeof(BuildingVertex), building->vertices.data(), GL_STATIC_DRAW);
			glGenBuffers(1, &entry.indexBuffer); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, entry.indexBuffer);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, building->indices.size() * 4, building->indices.data(), GL_STATIC_DRAW);
			auto attribute = [](GLuint index, GLint count, GLenum type, GLboolean isNormalized, size_t offset) {
				glEnableVertexAttribArray(index); glVertexAttribPointer(index, count, type, isNormalized, sizeof(BuildingVertex), reinterpret_cast<void*>(offset));
			};
			attribute(0, 2, GL_SHORT,          GL_TRUE,  offsetof(BuildingVertex, x));
			attribute(1, 2, GL_UNSIGNED_SHORT, GL_FALSE, offsetof(BuildingVertex, height));
			attribute(2, 2, GL_BYTE,           GL_FALSE, offsetof(BuildingVertex, normal));
			attribute(3, 2, GL_UNSIGNED_SHORT, GL_FALSE, offsetof(BuildingVertex, along)); // 벽을 따라 잰 거리, 건물 번호
			attribute(4, 2, GL_UNSIGNED_BYTE,  GL_FALSE, offsetof(BuildingVertex, random));
			glBindVertexArray(0);
			entry.bytes = building->vertices.size() * sizeof(BuildingVertex) + building->indices.size() * 4;
			m_buildingBytes += entry.bytes;
			building->vertices = {}; building->indices = {}; // 화면용은 GPU에만 남기고, 외곽선은 고르기·충돌 계산용으로 남김
			entry.data = std::move(building);
		}

		std::unique_ptr<std::vector<BuildingFacts>> facts;
		while (GetNow() < end && m_factsQueue.TakeResult(key, facts)) {
			auto found = m_buildings.find(key.GetId());
			if (found == m_buildings.end() || !found->second.data) continue; // 그사이 지워진 타일
			facts->resize(found->second.data->tile.records.size());
			found->second.facts = std::move(*facts);
			found->second.stylesRevision = 0; // 색을 다시 정함
			m_needRedraw = true;
		}

		std::unique_ptr<ImageData> image;
		while (GetNow() < end && m_imageQueue.TakeResult(key, image)) {
			ImageEntry& entry = m_images[key.GetId()];
			entry.used = m_frameNumber;
			m_needRedraw = true;
			if (!image) { entry.failedAt = GetNow(); if (m_retryAt < 0.0) m_retryAt = GetNow() + 61.0; continue; }
			if (image->width <= 0) continue; // 서버에 없는 그림
			static const float anisotropy = [] { GLfloat value = 1.0f; if (HasExtension("GL_EXT_texture_filter_anisotropic")) glGetFloatv(0x84FF, &value); return (std::min)(value, 8.0f); }();
			int32_t levels = 1; while (((std::max)(image->width, image->height) >> levels) > 0) levels++;
			glGenTextures(1, &entry.texture);
			glBindTexture(GL_TEXTURE_2D, entry.texture);
			glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, image->width, image->height);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, image->width, image->height, GL_RGBA, GL_UNSIGNED_BYTE, image->pixels.data());
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			if (anisotropy > 1.0f) glTexParameterf(GL_TEXTURE_2D, 0x84FE, anisotropy);
			entry.bytes = static_cast<int64_t>(image->width) * image->height * 4 * 4 / 3;
			m_imageBytes += entry.bytes;
		}
	}

	// 정해 둔 메모리를 넘으면 오래 쓰지 않은 타일부터 지운다
	void WorldScene::RemoveOldTiles()
	{
		if (m_frameNumber % 30 != 0) return;
		auto remove = [this](auto& map, auto isOver, auto release) {
			if (!isOver()) return;
			std::vector<std::pair<uint64_t, int64_t>> order;
			for (auto& [id, entry] : map) if (entry.used + 60 < m_frameNumber) order.push_back({ entry.used, id });
			std::sort(order.begin(), order.end());
			for (auto& [used, id] : order) { if (!isOver()) break; release(map[id]); map.erase(id); }
		};
		remove(m_images, [this] { return m_imageBytes > kImageBudget || m_images.size() > 20000; }, [this](ImageEntry& entry) { glDeleteTextures(1, &entry.texture); m_imageBytes -= entry.bytes; });
		remove(m_terrain, [this] { return m_terrain.size() > kTerrainBudget; }, [](TerrainEntry& entry) { glDeleteTextures(1, &entry.heights); glDeleteTextures(1, &entry.normals); });
		remove(m_buildings, [this] { return m_buildingBytes > kBuildingBudget || m_buildings.size() > 20000; }, [this](BuildingEntry& entry) { Release(entry); m_buildingBytes -= entry.bytes; });
		if (m_patches.size() > 20000) m_patches.clear(), m_visibleTerrain.clear(), m_visibleBuildings.clear();
	}

	const TilePatch& WorldScene::GetPatch(const TileKey& key)
	{
		NodeInfo& node = m_patches[key.GetId()];
		if (node.patch.meters == 0.0) node.patch = m_frame.MakePatch(key);
		return node.patch;
	}

	const WorldScene::TerrainEntry* WorldScene::FindTerrain(const TileKey& key, TileKey& found) const
	{
		for (found = key; found.z >= (m_worldFile.empty() ? kTerrainMinZoom : 0); found = found.GetParent()) {
			if (found.z > kTerrainMaxZoom) continue;
			auto entry = m_terrain.find(found.GetId());
			if (entry == m_terrain.end()) continue;
			if (entry->second.data) return &entry->second;
			if (IsSeaTile(found, !m_worldFile.empty())) return nullptr;
		}
		return nullptr;
	}
#pragma endregion

#pragma region 보이는 타일 고르기

	WorldScene::Box WorldScene::MakeBox(const TilePatch& patch, float minHeight, float maxHeight) const
	{
		Box box;
		box.axis[2] = glm::normalize(patch.ups[4]);
		box.axis[0] = glm::normalize(patch.points[5] - patch.points[3]);
		box.axis[0] = glm::normalize(box.axis[0] - box.axis[2] * glm::dot(box.axis[0], box.axis[2]));
		box.axis[1] = glm::cross(box.axis[2], box.axis[0]);
		glm::vec3 low(1e30f), high(-1e30f);
		for (int i = 0; i < 9; i++) for (float height : { minHeight, maxHeight }) {
			glm::vec3 p = patch.points[i] + patch.ups[i] * height, q(glm::dot(p, box.axis[0]), glm::dot(p, box.axis[1]), glm::dot(p, box.axis[2]));
			low = glm::min(low, q); high = glm::max(high, q);
		}
		if (m_frame.m_isGlobe) high.z += static_cast<float>(patch.meters * patch.meters / (32.0 * Geo::kSemiMajor)); // 기준점 사이로 볼록 나온 부분
		glm::vec3 middle = (low + high) * 0.5f;
		box.half = (high - low) * 0.5f;
		box.center = glm::vec3(patch.origin - m_camera.m_eye) + box.axis[0] * middle.x + box.axis[1] * middle.y + box.axis[2] * middle.z;
		return box;
	}

	bool WorldScene::IsNodeVisible(const TileKey& key, const TilePatch& patch, float minHeight, float maxHeight, const CullVolume& volume, float& distance, float widen) const
	{
		Box box = MakeBox(patch, minHeight, maxHeight);
		box.half.x *= widen; box.half.y *= widen;
		glm::vec3 outside(0.0f);
		for (int i = 0; i < 3; i++) outside[i] = (std::max)(std::abs(glm::dot(box.center, box.axis[i])) - box.half[i], 0.0f);
		distance = glm::length(outside);
		if (m_frame.m_isGlobe && key.z < 3) return true; // 지구를 크게 덮는 타일은 상자로 나타낼 수 없음
		for (int32_t i = 0; i < volume.count; i++) {
			glm::vec3 n(volume.planes[i]);
			float reach = std::abs(glm::dot(n, box.axis[0])) * box.half.x + std::abs(glm::dot(n, box.axis[1])) * box.half.y + std::abs(glm::dot(n, box.axis[2])) * box.half.z;
			if (glm::dot(n, box.center) + volume.planes[i].w + reach < 0.0f) return false;
		}
		if (m_frame.m_isGlobe) { // 지평선 너머: 타원체를 구로 바꾼 공간에서 지구에 가려지는지 확인
			// 기준점 9개만 보면 넓은 타일 한가운데 있을 때 놓치므로 타일 안에서 카메라와 가장 가까운 지점을 먼저 확인
			glm::dvec2 northWest = Geo::TileToLonLat({ key.x * 1.0, key.y * 1.0 }, key.z), southEast = Geo::TileToLonLat({ key.x + 1.0, key.y + 1.0 }, key.z);
			double middle = (northWest.x + southEast.x) * 0.5, half = (southEast.x - northWest.x) * 0.5;
			glm::dvec3 closest(middle + std::clamp(std::remainder(m_camera.m_longitude - middle, 360.0), -half, half), std::clamp(m_camera.m_latitude, southEast.y, northWest.y), maxHeight + 100.0);
			bool isHidden = IsBeyondHorizon(m_frame.ToWorld(closest));
			for (int i = 0; i < 9 && isHidden; i++) isHidden = IsBeyondHorizon(patch.origin + glm::dvec3(patch.points[i] + patch.ups[i] * (maxHeight + 100.0f)));
			if (isHidden) return false;
		}
		return true;
	}

	bool WorldScene::IsBeyondHorizon(const glm::dvec3& world) const
	{
		const glm::dvec3 scale(1.0 / Geo::kSemiMajor, 1.0 / Geo::kSemiMajor, 1.0 / (Geo::kSemiMajor * (1.0 - Geo::kFlattening)));
		glm::dvec3 eye = m_camera.m_eye * scale, to = world * scale - eye;
		double horizon = glm::dot(eye, eye) - 1.0, along = -glm::dot(to, eye);
		return horizon > 0.0 && along > horizon && along * along > horizon * glm::dot(to, to);
	}

	std::vector<TileKey> WorldScene::GetRootTiles() const
	{
		if (m_frame.m_isGlobe) return { { 0, 0, 0 } };
		std::vector<TileKey> roots; // 평면은 한국 둘레만 (경도 112~146도, 위도 22~49도)
		for (int32_t y = 11; y <= 13; y++) for (int32_t x = 26; x <= 28; x++) roots.push_back({ 5, x, y });
		return roots;
	}

	// 타일의 그림 한 점이 화면 한 픽셀보다 커지면 넷으로 나눈다. 가까운 곳은 작은 타일, 먼 곳은 큰 타일이 됨
	void WorldScene::SelectTerrain(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting)
	{
		nodes.clear();
		std::vector<TileKey> stack = GetRootTiles();
		const float splitRatio = static_cast<float>(m_pixelsPerRadian / 256.0 / 1.5 * m_settings.detail);
		const double now = GetNow();
		if (isRequesting) m_retryAt = -1.0;
		auto requestImage = [&](const TileKey& key, float priority) {
			auto entry = m_images.find(key.GetId());
			if (entry == m_images.end()) { m_imageRequests.push_back({ key, priority }); return; }
			entry->second.used = m_frameNumber;
			if (entry->second.failedAt < 0.0) return;
			if (now - entry->second.failedAt > 60.0) { m_images.erase(entry); m_imageRequests.push_back({ key, priority + 10.0f }); }
			else if (m_retryAt < 0.0 || entry->second.failedAt + 61.0 < m_retryAt) m_retryAt = entry->second.failedAt + 61.0;
		};
		const int32_t terrainMin = m_worldFile.empty() ? kTerrainMinZoom : 0, styleMin = GetStyleMinZoom();
		while (!stack.empty()) {
			TileKey key = stack.back(); stack.pop_back();
			if (!m_settings.IsInArea(key)) continue;
			const TilePatch& patch = GetPatch(key);
			TileKey found;
			const TerrainEntry* terrain = FindTerrain(key, found);
			float low = terrain ? (std::min)(terrain->data->minHeight, 0.0f) : 0.0f, high = terrain ? terrain->data->maxHeight : 0.0f;
			float distance;
			if (!IsNodeVisible(key, patch, low, high, volume, distance)) continue;
			if (isRequesting) {
				float priority = distance / static_cast<float>(patch.meters);
				if (key.z >= terrainMin && key.z <= kTerrainMaxZoom) {
					auto entry = m_terrain.find(key.GetId());
					if (entry != m_terrain.end()) entry->second.used = m_frameNumber;
					else m_terrainRequests.push_back({ key, priority });
				}
				if (m_settings.isShowMap) {
					TileKey image = key;
					image.layer = static_cast<int32_t>(MapStyle::World);
					if (!m_worldFile.empty() && key.z <= kWorldImageMaxZoom) requestImage(image, priority);
					image.layer = static_cast<int32_t>(m_settings.mapStyle);
					if (key.z >= styleMin && IsVWorldArea(key)) requestImage(image, priority);
				}
			}
			bool isSplit = key.z < (std::min)(kImageMaxZoom, m_settings.maxZoom) && (distance < patch.meters * splitRatio || (m_frame.m_isGlobe && key.z < 4)); // 지구에서 넓은 타일은 2차식으로 둥근 모양을 나타낼 수 없음
			if (isSplit) for (int32_t i = 0; i < 4; i++) stack.push_back(key.GetChild(i));
			else nodes.push_back({ key, &patch, distance });
		}
		std::sort(nodes.begin(), nodes.end(), [](const DrawNode& a, const DrawNode& b) { return a.distance < b.distance; }); // 가까운 것부터 그려 가려진 픽셀 계산을 줄임
	}

	bool WorldScene::CollectBuilding(const TileKey& key, const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting)
	{
		if (!m_settings.IsInArea(key)) return true;
		auto found = m_buildings.find(key.GetId());
		const BuildingData* data = found != m_buildings.end() ? found->second.data.get() : nullptr;
		const TilePatch& patch = GetPatch(key);
		float distance;
		if (!IsNodeVisible(key, patch, data && key.z == kBuildingMaxZoom ? data->minHeight : -50.0f, data && key.z == kBuildingMaxZoom ? data->maxHeight : 1500.0f, volume, distance, data ? (std::max)(data->tile.header.range * 2.0f, 1.0f) : 1.2f)) return true;
		const float range = static_cast<float>(m_settings.detail);
		if (key.z == kBuildingMinZoom && distance > kBuildingRange[key.z - kBuildingMinZoom] * range) return true;

		if (key.z < (std::min)(kBuildingMaxZoom, m_settings.maxZoom) && distance < kBuildingRange[key.z + 1 - kBuildingMinZoom] * range) {
			size_t mark = nodes.size();
			bool isComplete = true;
			for (int32_t i = 0; i < 4; i++) isComplete &= CollectBuilding(key.GetChild(i), volume, nodes, isRequesting);
			if (isComplete) return true;
			if (data) nodes.resize(mark); // 자식이 다 준비되기 전에는 넓은 타일로 대신함
			else return false;
		}
		if (found != m_buildings.end()) {
			if (isRequesting) found->second.used = m_frameNumber;
			if (data) nodes.push_back({ key, &patch, distance });
			if (data && m_styles.NeedFacts() && m_factsReader && found->second.facts.empty()) m_factsRequests.push_back({ key, distance });
			return true;
		}
		if (isRequesting) m_buildingRequests.push_back({ key, distance / static_cast<float>(patch.meters) });
		return false;
	}

	void WorldScene::SelectBuildings(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting)
	{
		nodes.clear();
		if (!m_settings.isShowBuilding || m_camera.m_height > kBuildingRange[0] * m_settings.detail + 2000.0) return;
		// 카메라 둘레의 가장 넓은 건물 타일부터 확인
		glm::dvec2 center = Geo::LonLatToTile({ m_camera.m_longitude, m_camera.m_latitude }, kBuildingMinZoom);
		double meters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(m_camera.m_latitude * Geo::kDegToRad) / std::ldexp(1.0, kBuildingMinZoom);
		int32_t reach = static_cast<int32_t>(std::ceil(kBuildingRange[0] * m_settings.detail / meters));
		for (int32_t y = -reach; y <= reach; y++) for (int32_t x = -reach; x <= reach; x++)
		{
			TileKey key{ kBuildingMinZoom, static_cast<int32_t>(center.x) + x, static_cast<int32_t>(center.y) + y };
			glm::dvec2 place = Geo::TileToLonLat({ key.x + 0.5, key.y + 0.5 }, key.z);
			if (IsBuildingArea(place)) CollectBuilding(key, volume, nodes, isRequesting);
		}
		std::sort(nodes.begin(), nodes.end(), [](const DrawNode& a, const DrawNode& b) { return a.distance < b.distance; });
	}
#pragma endregion

#pragma region 빛과 투영

	// 날짜와 시각으로 태양 방향과 하늘빛을 정한다
	void WorldScene::UpdateSun()
	{
		const glm::dvec3 local = GetSunDirection(m_camera.m_longitude, m_camera.m_latitude, m_settings.hour, m_settings.dayOfYear);
		glm::vec3 sun = glm::vec3(m_frame.GetAxes({ m_camera.m_longitude, m_camera.m_latitude, 0.0 }) * local);
		float altitude = static_cast<float>(local.z);
		auto smooth = [](float a, float b, float x) { float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); };
		float day = smooth(-0.12f, 0.12f, altitude), high = smooth(0.0f, 0.45f, altitude), strength = smooth(-0.02f, 0.10f, altitude);

		// 우주에서는 카메라 아래가 밤이어도 해가 비치는 쪽이 보여야 하므로, 밝기를 낮 기준으로 두고 셰이더가 지점마다 밤을 계산
		const float space = m_frame.m_isGlobe ? smooth(100000.0f, 1500000.0f, static_cast<float>(m_camera.m_height)) : 0.0f;
		day = glm::mix(day, 1.0f, space); high = glm::mix(high, 1.0f, space); strength = glm::mix(strength, 1.0f, space);
		m_uniforms.sunDirection = glm::vec4(sun, day);
		m_uniforms.sunColor     = glm::vec4(glm::mix(glm::vec3(1.0f, 0.55f, 0.28f), glm::vec3(0.86f, 0.82f, 0.74f), high) * strength, space);
		m_uniforms.skyLight     = glm::vec4(glm::mix(glm::vec3(0.17f, 0.21f, 0.33f), glm::mix(glm::vec3(0.36f, 0.37f, 0.45f), glm::vec3(0.38f, 0.43f, 0.51f), high), day), 0.0f);
		m_uniforms.groundLight  = glm::vec4(glm::mix(glm::vec3(0.05f, 0.06f, 0.09f), glm::vec3(0.40f, 0.39f, 0.37f), day), 0.0f);
		glm::vec3 fog    = glm::mix(glm::vec3(0.05f, 0.07f, 0.12f), glm::mix(glm::vec3(0.86f, 0.62f, 0.46f), glm::vec3(0.76f, 0.84f, 0.92f), high), day);
		glm::vec3 zenith = glm::mix(glm::vec3(0.01f, 0.02f, 0.05f), glm::mix(glm::vec3(0.25f, 0.33f, 0.52f), glm::vec3(0.25f, 0.47f, 0.80f), high), day);
		double horizon = 3570.0 * std::sqrt((std::max)(m_camera.m_height, 1.0)) * (1.0 + space * 8.0); // 우주에서는 땅이 뿌옇게 덮이지 않게
		m_uniforms.fogColor    = glm::vec4(fog, m_settings.isShowFog ? static_cast<float>(1.0 / (std::max)(35000.0, horizon * 1.5)) : 0.0f);
		m_uniforms.zenithColor = glm::vec4(zenith, static_cast<float>(m_camera.m_height));
		m_uniforms.up          = glm::vec4(glm::vec3(m_camera.m_worldUp), static_cast<float>(std::fmod(GetNow(), 3600.0)));
		m_uniforms.earthCenter = m_frame.m_isGlobe ? glm::vec4(glm::vec3(-m_camera.m_eye), static_cast<float>(Geo::kSemiMajor)) : glm::vec4(0.0f);
	}

	// 보이는 타일까지의 거리에 맞춰 가까운 면과 먼 면을 정한다
	void WorldScene::UpdateProjection(int32_t width, int32_t height)
	{
		m_nearest = 1e30f; m_farthest = 100.0f;
		for (const DrawNode& node : m_visibleTerrain) { m_nearest = (std::min)(m_nearest, node.distance); m_farthest = (std::max)(m_farthest, node.distance + static_cast<float>(node.patch->meters) * 1.5f); }
		for (const DrawNode& node : m_visibleBuildings) m_nearest = (std::min)(m_nearest, node.distance);
		for (Pole& pole : m_poles) {
			const double side = &pole == m_poles ? 1.0 : -1.0;
			glm::dvec3 closest(m_camera.m_longitude, side * (std::max)(side * m_camera.m_latitude, 85.05), 3000.0);
			const bool isInArea = side > 0.0 ? m_settings.area.w > 85.05 : m_settings.area.y < -85.05;
			pole.isVisible = m_frame.m_isGlobe && pole.indexCount && isInArea && !IsBeyondHorizon(m_frame.ToWorld(closest));
			if (!pole.isVisible) continue;
			closest.z = 0.0;
			double distance = glm::length(m_frame.ToWorld(closest) - m_camera.m_eye);
			m_nearest = (std::min)(m_nearest, static_cast<float>((std::max)(distance - 4000.0, 5.0)));
			m_farthest = (std::max)(m_farthest, static_cast<float>(distance + 1200000.0));
		}
		m_objects.Prepare(*this, m_camera, m_frame, m_nearest, m_farthest);
		if (m_nearest > 1e29f) m_nearest = 1.0f;
		// 가까운 면은 화면 모서리 방향으로도 잘리지 않게 줄임
		double tangent = std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad), diagonal = std::sqrt(1.0 + tangent * tangent * (1.0 + m_camera.m_aspect * m_camera.m_aspect));
		double nearPlane = std::clamp(m_nearest * 0.8 / diagonal, 0.3, 1.0e6), farPlane = (std::max)(m_farthest * 1.05, nearPlane * 10.0);

		glm::mat4 projection(0.0f);
		projection[0][0] = static_cast<float>(1.0 / (tangent * m_camera.m_aspect));
		projection[1][1] = static_cast<float>(1.0 / tangent);
		projection[2][3] = -1.0f;
		if (m_isReversedZ) { projection[2][2] = static_cast<float>(nearPlane / (farPlane - nearPlane)); projection[3][2] = static_cast<float>(farPlane * nearPlane / (farPlane - nearPlane)); }
		else { projection[2][2] = static_cast<float>(-(farPlane + nearPlane) / (farPlane - nearPlane)); projection[3][2] = static_cast<float>(-2.0 * farPlane * nearPlane / (farPlane - nearPlane)); }
		glm::vec3 r(m_camera.m_right), u(m_camera.m_up), f(m_camera.m_forward);
		glm::mat4 view(glm::vec4(r.x, u.x, -f.x, 0.0f), glm::vec4(r.y, u.y, -f.y, 0.0f), glm::vec4(r.z, u.z, -f.z, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)); // 카메라가 원점이므로 회전만
		m_uniforms.viewProjection = projection * view;
		m_uniforms.inverseViewProjection = glm::inverse(m_uniforms.viewProjection);
	}

	// 가까운 곳, 중간, 먼 곳을 나눠 그림자 맵 3장을 배치 (CSM)
	void WorldScene::UpdateCascades(double viewDistance)
	{
		const float start = (std::max)(m_nearest * 0.9f, 5.0f), end = static_cast<float>(viewDistance);
		const double tangent = std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad), k2 = tangent * tangent * (1.0 + m_camera.m_aspect * m_camera.m_aspect);
		const glm::vec3 sun(m_uniforms.sunDirection);
		glm::dmat3 axes = m_frame.GetAxes({ m_camera.m_longitude, m_camera.m_latitude, 0.0 });
		glm::vec3 right = glm::normalize(glm::cross(glm::vec3(axes[1]), sun)), up = glm::cross(sun, right);

		m_cascadeCount = end / start < 2.5f ? 1 : kCascadeCount; // 위에서 내려다볼 때처럼 거리 차이가 작으면 한 장이면 충분
		m_uniforms.cascadeFar = glm::vec4(end);
		float previous = start;
		const float nearShare = glm::mix(0.97f, 0.8f, glm::smoothstep(20.0f, 200.0f, start)); // 땅에 서서 볼 때는 첫 장을 더 가까이 모아 사람 크기의 그림자도 또렷하게
		for (int32_t i = 0; i < m_cascadeCount; i++) {
			float ratio = static_cast<float>(i + 1) / m_cascadeCount;
			float split = glm::mix(start + (end - start) * ratio, start * std::pow(end / start, ratio), nearShare);
			// 이 거리 구간을 감싸는 구. 카메라를 돌려도 크기가 변하지 않아 그림자가 떨리지 않음
			double d0 = previous / std::sqrt(1.0 + k2), d1 = split;
			double c = (std::min)((d0 + d1) * 0.5 * (1.0 + k2), d1), radius = std::sqrt((std::max)((d1 - c) * (d1 - c) + k2 * d1 * d1, (d0 - c) * (d0 - c) + k2 * d0 * d0));
			glm::dvec3 center = m_camera.m_forward * c;
			double texel = 2.0 * radius / kShadowSize;
			auto snap = [&](const glm::vec3& axis) { double eye = glm::dot(m_camera.m_eye, glm::dvec3(axis)); return std::floor((eye + glm::dot(center, glm::dvec3(axis))) / texel) * texel - eye; };
			float cx = static_cast<float>(snap(right)), cy = static_cast<float>(snap(up)), cz = static_cast<float>(glm::dot(center, glm::dvec3(sun)));
			float r = static_cast<float>(radius), top = cz + r + kCasterDistance, bottom = cz - r;

			glm::mat4 toBox(glm::vec4(right.x / r, up.x / r, -sun.x / (top - bottom), 0.0f), glm::vec4(right.y / r, up.y / r, -sun.y / (top - bottom), 0.0f),
				glm::vec4(right.z / r, up.z / r, -sun.z / (top - bottom), 0.0f), glm::vec4(-cx / r, -cy / r, top / (top - bottom), 1.0f)); // xy -1~1, z 0~1
			Cascade& cascade = m_cascades[i];
			cascade.radius = r;
			cascade.render = glm::mat4(glm::vec4(1, 0, 0, 0), glm::vec4(0, 1, 0, 0), glm::vec4(0, 0, 2, 0), glm::vec4(0, 0, -1, 1)) * toBox;
			m_uniforms.cascade[i] = glm::mat4(glm::vec4(0.5f, 0, 0, 0), glm::vec4(0, 0.5f, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(0.5f, 0.5f, 0, 1)) * toBox;
			m_uniforms.cascadeFar[i] = split;
			m_uniforms.cascadeTexel[i] = static_cast<float>(texel);
			cascade.volume.count = 6;
			cascade.volume.planes[0] = glm::vec4(right, r - cx);  cascade.volume.planes[1] = glm::vec4(-right, r + cx);
			cascade.volume.planes[2] = glm::vec4(up, r - cy);     cascade.volume.planes[3] = glm::vec4(-up, r + cy);
			cascade.volume.planes[4] = glm::vec4(sun, -bottom);   cascade.volume.planes[5] = glm::vec4(-sun, top);
			previous = split;
		}
		m_uniforms.cascadeFar.w = 1.0f / kShadowSize;
	}
#pragma endregion

#pragma region 그리기

	void WorldScene::SetPatch(Program& program, const TilePatch& patch)
	{
		program.Set("u_origin", glm::vec3(patch.origin - m_camera.m_eye));
		program.Set("u_points", patch.points.data(), 9);
		program.Set("u_ups", patch.ups.data(), 9);
	}

	void WorldScene::DrawTerrain(Program& program, const std::vector<DrawNode>& nodes, bool isShadow)
	{
		program.Use();
		if (!isShadow) { program.Set("u_heights", 0); program.Set("u_normals", 1); program.Set("u_image", 2); program.Set("u_shadowMap", 3); }
		for (const DrawNode& node : nodes) {
			SetPatch(program, *node.patch);
			TileKey found;
			const TerrainEntry* terrain = FindTerrain(node.key, found);
			glm::vec4 rect(0.0f, 0.0f, 1.0f, 1.0f);
			int32_t difference = 0;
			if (terrain) {
				difference = node.key.z - found.z;
				float size = std::ldexp(1.0f, -difference);
				rect = glm::vec4((node.key.x - (found.x << difference)) * size, (node.key.y - (found.y << difference)) * size, size, size);
			}
			glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, terrain ? terrain->heights : m_seaHeights);
			program.Set("u_heightRect", rect);
			program.Set("u_heightStep", terrain ? terrain->data->tile.step : kHeightStep);
			program.Set("u_skirt", static_cast<float>((std::min)(node.patch->meters * 0.03, 3000.0)));
			if (!isShadow) {
				glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, terrain ? terrain->normals : m_seaNormals);
				// 이 타일의 그림이 아직 없으면 받아 둔 상위 타일의 해당 부분을 사용
				glm::vec4 imageRect(0.0f, 0.0f, 1.0f, 1.0f);
				GLuint texture = m_settings.isShowMap ? FindImage(node.key, imageRect) : 0;
				glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, texture ? texture : m_whiteTexture);
				program.Set("u_imageRect", imageRect);
				program.Set("u_hasImage", texture ? 1.0f : 0.0f);
				// 물결 무늬는 줌 15 타일 하나에 꼭 맞게 되풀이되므로 줌이 달라도 이어짐
				const int32_t deeper = (std::max)(node.key.z - 15, 0), mask = (1 << deeper) - 1;
				program.Set("u_waveRect", glm::vec4(static_cast<float>(node.key.x & mask) / (mask + 1), static_cast<float>(node.key.y & mask) / (mask + 1), node.key.z >= 10 ? std::ldexp(1.0f, 15 - node.key.z) : 0.0f, 0.0f));
			}
			// 바다는 평면이면 한 칸으로 충분하고, 지구는 굽은 모양을 위해 칸이 필요
			const Grid& grid = m_grids[terrain ? (std::max)(6 - difference, 0) : m_frame.m_isGlobe && node.key.z < 10 ? 5 : 1];
			glBindVertexArray(grid.vao);
			glDrawElements(GL_TRIANGLES, grid.indexCount, GL_UNSIGNED_SHORT, nullptr);
			PerfStats::Get().AddDraw(GL_TRIANGLES, grid.indexCount);
		}
	}

	int32_t WorldScene::GetStyleMinZoom() const { return m_frame.m_isGlobe && !m_worldFile.empty() && m_camera.m_height > 500000.0 ? kImageMaxZoom + 1 : 6; } // 지구를 높은 곳에서 볼 때는 화면 전체를 전 세계 그림 하나로 그림

	GLuint WorldScene::FindImage(const TileKey& node, glm::vec4& rect)
	{
		const int32_t styleMin = GetStyleMinZoom();
		for (TileKey key = node; key.z >= 0; key = key.GetParent()) {
			for (MapStyle style : { m_settings.mapStyle, MapStyle::World }) {
				if (style != MapStyle::World && (key.z < styleMin || !IsVWorldArea(key))) continue;
				if (style == MapStyle::World && key.z > kWorldImageMaxZoom) continue;
				key.layer = static_cast<int32_t>(style);
				auto image = m_images.find(key.GetId());
				if (image == m_images.end() || !image->second.texture) continue;
				image->second.used = m_frameNumber;
				int32_t up = node.z - key.z; float size = std::ldexp(1.0f, -up);
				rect = glm::vec4((node.x - (key.x << up)) * size, (node.y - (key.y << up)) * size, size, size);
				return image->second.texture;
			}
		}
		return 0;
	}

	bool WorldScene::IsRetryTime() const { return m_retryAt >= 0.0 && GetNow() > m_retryAt; }

	// 극지방: 극점을 중심으로 한 고리 17개. 바깥 고리 하나는 타일과의 틈을 가리려고 아래로 내림
	void WorldScene::CreatePoles()
	{
		constexpr int32_t columns = 256, rows = 16; // Tools/world/make_world_tiles.py와 같은 값
		for (int32_t index = 0; index < 2 && !m_worldFile.empty(); index++) {
			std::vector<uint8_t> packed, raw, image;
			if (!ReadBlob(m_worldFile, TileLayer::PolarHeight, { 0, index, 0 }, packed) || !Decompress(packed.data(), packed.size(), raw) || raw.size() != (columns + 1) * (rows + 1) * sizeof(float)) continue;
			Pole& pole = m_poles[index];
			pole.heights.resize((columns + 1) * (rows + 1));
			memcpy(pole.heights.data(), raw.data(), raw.size());
			const double sign = index == 0 ? 1.0 : -1.0, edge = Geo::TileToLonLat({ 0.0, 0.0 }, 0).y;
			WorldFrame globe; globe.m_isGlobe = true;
			pole.center = globe.ToWorld({ 0.0, sign * 90.0, 0.0 });
			struct Vertex { glm::vec3 position; float height; glm::vec3 up; glm::vec2 image; };
			std::vector<Vertex> vertices; std::vector<uint16_t> indices;
			for (int32_t row = -1; row <= rows; row++) for (int32_t column = 0; column <= columns; column++) {
				const double latitude = edge + (90.0 - edge) * (std::max)(row, 0) / rows, longitude = -180.0 + 360.0 * column / columns, angle = longitude * Geo::kDegToRad, radius = (90.0 - latitude) / (90.0 - 84.8);
				const float height = pole.heights[static_cast<size_t>((std::max)(row, 0)) * (columns + 1) + column];
				Vertex vertex;
				vertex.position = glm::vec3(globe.ToWorld({ longitude, sign * latitude, height - (row < 0 ? 20000.0 : 0.0) }) - pole.center);
				vertex.height = height; vertex.up = glm::vec3(globe.GetUp({ longitude, sign * latitude, 0.0 }));
				vertex.image = glm::vec2(std::cos(angle) * radius, std::sin(angle) * radius) * 0.5f + 0.5f;
				vertices.push_back(vertex);
			}
			for (int32_t row = 0; row <= rows; row++) for (int32_t column = 0; column < columns; column++) {
				uint16_t a = static_cast<uint16_t>(row * (columns + 1) + column), b = a + 1, c = static_cast<uint16_t>(a + columns + 1), d = c + 1;
				if (index == 0) for (uint16_t i : { a, b, d, a, d, c }) indices.push_back(i);
				else            for (uint16_t i : { a, d, b, a, c, d }) indices.push_back(i);
			}
			pole.indexCount = static_cast<int32_t>(indices.size());
			glGenVertexArrays(1, &pole.vao); glBindVertexArray(pole.vao); glGenBuffers(2, pole.buffers);
			glBindBuffer(GL_ARRAY_BUFFER, pole.buffers[0]); glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), vertices.data(), GL_STATIC_DRAW);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, pole.buffers[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * 2, indices.data(), GL_STATIC_DRAW);
			const GLint sizes[] = { 3, 1, 3, 2 }; size_t offset = 0;
			for (GLuint i = 0; i < 4; i++) { glEnableVertexAttribArray(i); glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offset)); offset += sizes[i] * sizeof(float); }
			glBindVertexArray(0);
			std::unique_ptr<ImageData> picture = ReadBlob(m_worldFile, TileLayer::PolarImage, { 0, index, 0 }, image) ? DecodeImage(image) : nullptr;
			if (!picture) continue;
			glGenTextures(1, &pole.texture); glBindTexture(GL_TEXTURE_2D, pole.texture);
			glTexStorage2D(GL_TEXTURE_2D, 8, GL_RGBA8, picture->width, picture->height);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, picture->width, picture->height, GL_RGBA, GL_UNSIGNED_BYTE, picture->pixels.data());
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		}
	}

	float WorldScene::GetPoleHeight(double longitude, double latitude) const
	{
		const Pole& pole = m_poles[latitude > 0.0 ? 0 : 1];
		const double edge = Geo::TileToLonLat({ 0.0, 0.0 }, 0).y;
		if (pole.heights.empty()) return 0.0f;
		int32_t row = std::clamp(static_cast<int32_t>(std::lround((std::abs(latitude) - edge) / (90.0 - edge) * 16.0)), 0, 16), column = std::clamp(static_cast<int32_t>(std::lround((std::remainder(longitude, 360.0) + 180.0) / 360.0 * 256.0)), 0, 256);
		return pole.heights[static_cast<size_t>(row) * 257 + column];
	}

	void WorldScene::DrawPoles()
	{
		for (Pole& pole : m_poles) {
			if (!pole.isVisible) continue;
			m_poleProgram.Use();
			m_poleProgram.Set("u_origin", glm::vec3(pole.center - m_camera.m_eye));
			m_poleProgram.Set("u_normals", 1); m_poleProgram.Set("u_image", 2); m_poleProgram.Set("u_shadowMap", 3);
			m_poleProgram.Set("u_hasImage", m_settings.isShowMap && pole.texture ? 1.0f : 0.0f);
			glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, m_seaNormals);
			glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, pole.texture ? pole.texture : m_whiteTexture);
			glBindVertexArray(pole.vao);
			glDrawElements(GL_TRIANGLES, pole.indexCount, GL_UNSIGNED_SHORT, nullptr);
			PerfStats::Get().AddDraw(GL_TRIANGLES, pole.indexCount);
		}
	}

	// 타일 안 건물마다 한 칸인 그림에 색을 적는다. 정점을 다시 만들지 않으므로 색을 바꿔도 금방 반영됨
	void WorldScene::UpdateStyles(BuildingEntry& entry)
	{
		if (entry.stylesRevision == m_styles.GetRevision()) return;
		entry.stylesRevision = m_styles.GetRevision();
		const std::vector<BuildingRecord>& records = entry.data->tile.records;
		constexpr size_t width = 256; // building.vert와 같은 값
		std::vector<glm::u8vec4> colors;
		if (!m_styles.IsDefault()) {
			colors.resize((records.size() + width - 1) / width * width);
			bool isDefault = true;
			for (size_t i = 0; i < records.size(); i++) {
				colors[i] = m_styles.GetStyle(records[i], entry.facts.empty() ? nullptr : &entry.facts[i]);
				isDefault &= colors[i].a == BuildingStyles::kDefault;
			}
			if (isDefault) colors.clear();
		}
		glDeleteTextures(1, &entry.styles); entry.styles = 0;
		if (colors.empty()) return;
		glGenTextures(1, &entry.styles); glBindTexture(GL_TEXTURE_2D, entry.styles);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, static_cast<GLsizei>(colors.size() / width));
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, static_cast<GLsizei>(colors.size() / width), GL_RGBA, GL_UNSIGNED_BYTE, colors.data());
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}

	void WorldScene::DrawBuildings(Program& program, const std::vector<DrawNode>& nodes, bool isShadow)
	{
		program.Use();
		if (!isShadow) program.Set("u_shadowMap", 3);
		program.Set("u_styles", 4);
		glActiveTexture(GL_TEXTURE4);
		for (const DrawNode& node : nodes) {
			auto found = m_buildings.find(node.key.GetId());
			if (found == m_buildings.end() || !found->second.indexCount) continue;
			SetPatch(program, *node.patch);
			program.Set("u_range", found->second.data->tile.header.range);
			UpdateStyles(found->second);
			program.Set("u_hasStyles", found->second.styles ? 1 : 0);
			glBindTexture(GL_TEXTURE_2D, found->second.styles ? found->second.styles : m_whiteTexture);
			glBindVertexArray(found->second.vao);
			glDrawElements(GL_TRIANGLES, found->second.indexCount, GL_UNSIGNED_INT, nullptr);
			PerfStats::Get().AddDraw(GL_TRIANGLES, found->second.indexCount);
		}
	}

	void WorldScene::DrawSelection()
	{
		if (!m_selectTriangles || !m_settings.isShowBuilding) return;
		auto found = m_buildings.find(m_selected.tile.GetId());
		if (found != m_buildings.end() && !found->second.facts.empty() || !m_styles.NeedFacts()) { // 범례로 숨긴 건물이면 상자도 숨김
			const BuildingFacts* facts = found != m_buildings.end() && m_selected.buildingIndex < found->second.facts.size() ? &found->second.facts[m_selected.buildingIndex] : nullptr;
			if (m_styles.GetStyle(m_selected.building, facts).a == BuildingStyles::kHidden) return;
		}
		m_selectProgram.Use();
		SetPatch(m_selectProgram, GetPatch(m_selected.tile));
		m_selectProgram.Set("u_range", 1.0f);
		glBindVertexArray(m_selectVao);
		glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDisable(GL_CULL_FACE);
		m_selectProgram.Set("u_color", glm::vec4(1.0f, 0.55f, 0.10f, 0.45f));
		glDrawArrays(GL_TRIANGLES, 0, m_selectTriangles);
		m_selectProgram.Set("u_color", glm::vec4(1.0f, 0.35f, 0.0f, 1.0f));
		glDrawArrays(GL_LINES, m_selectTriangles, m_selectLines);
		glDisable(GL_BLEND);
	}

	void WorldScene::ResizeTargets(int32_t width, int32_t height)
	{
		if (width == m_targetWidth && height == m_targetHeight && m_settings.samples == m_targetSamples) return;
		m_targetWidth = width; m_targetHeight = height; m_targetSamples = m_settings.samples;
		if (!m_sceneTarget) { glGenFramebuffers(1, &m_sceneTarget); glGenFramebuffers(1, &m_resolveTarget); glGenFramebuffers(1, &m_depthTarget); glGenFramebuffers(1, &m_ambientTarget); }
		glDeleteRenderbuffers(1, &m_sceneColor); glDeleteRenderbuffers(1, &m_sceneDepth); glDeleteTextures(1, &m_resolveColor); glDeleteTextures(1, &m_depthMap); glDeleteTextures(1, &m_ambientMap);
		GLint maxSamples = 1; glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
		int32_t samples = m_settings.samples > 1 ? (std::min)(m_settings.samples, maxSamples) : 0;
		glGenRenderbuffers(1, &m_sceneColor); glBindRenderbuffer(GL_RENDERBUFFER, m_sceneColor);
		glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, width, height);
		glGenRenderbuffers(1, &m_sceneDepth); glBindRenderbuffer(GL_RENDERBUFFER, m_sceneDepth);
		glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT32F, width, height);
		glBindFramebuffer(GL_FRAMEBUFFER, m_sceneTarget);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_sceneColor);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_sceneDepth);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) Log("화면 버퍼를 만들지 못함");
		glGenTextures(1, &m_resolveColor); glBindTexture(GL_TEXTURE_2D, m_resolveColor);
		glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
		glBindFramebuffer(GL_FRAMEBUFFER, m_resolveTarget);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_resolveColor, 0);

		// 구석 음영: 깊이는 화면과 같은 크기, 음영은 가로세로 절반
		auto create = [](GLuint& texture, GLenum format, int32_t w, int32_t h) {
			glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture);
			glTexStorage2D(GL_TEXTURE_2D, 1, format, w, h);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		};
		create(m_depthMap, GL_DEPTH_COMPONENT32F, width, height);
		glBindFramebuffer(GL_FRAMEBUFFER, m_depthTarget);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_depthMap, 0);
		create(m_ambientMap, GL_R8, (width + 1) / 2, (height + 1) / 2);
		glBindFramebuffer(GL_FRAMEBUFFER, m_ambientTarget);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_ambientMap, 0);
	}

	// 건물 사이나 벽 아래처럼 하늘이 덜 보이는 곳을 어둡게 함
	void WorldScene::DrawAmbient(int32_t width, int32_t height)
	{
		const float radius = 14.0f, range = 3500.0f;
		if (!m_settings.isShowAmbient || !m_settings.isShowShadow || m_nearest > range) return;
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_sceneTarget); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_depthTarget);
		glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);

		const glm::vec4 view(width, height, m_pixelsPerRadian, m_isReversedZ ? 1.0f : 0.0f);
		glDisable(GL_DEPTH_TEST);
		glBindVertexArray(m_emptyVao);
		glBindFramebuffer(GL_FRAMEBUFFER, m_ambientTarget);
		glViewport(0, 0, (width + 1) / 2, (height + 1) / 2);
		glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, m_depthMap);
		m_ambientProgram.Use(); m_ambientProgram.Set("u_depth", 0); m_ambientProgram.Set("u_view", view); m_ambientProgram.Set("u_radius", radius); m_ambientProgram.Set("u_range", range);
		glDrawArrays(GL_TRIANGLES, 0, 3);

		glBindFramebuffer(GL_FRAMEBUFFER, m_sceneTarget);
		glViewport(0, 0, width, height);
		glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, m_ambientMap);
		m_ambientApply.Use(); m_ambientApply.Set("u_depth", 0); m_ambientApply.Set("u_occlusion", 1); m_ambientApply.Set("u_view", view);
		glEnable(GL_BLEND); glBlendFunc(GL_ZERO, GL_SRC_COLOR); // 그려진 색에 곱함
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glDisable(GL_BLEND); glEnable(GL_DEPTH_TEST);
	}

	void WorldScene::Render(int32_t x, int32_t y, int32_t width, int32_t height)
	{
		if (!m_isReady || width <= 0 || height <= 0) return;
		m_frameNumber++;
		m_needRedraw = false;
		ReceiveTiles();

		m_camera.m_aspect = static_cast<double>(width) / height;
		float ground = GetGroundHeight(m_camera.m_longitude, m_camera.m_latitude);
		if (m_camera.m_height < ground + 2.0) m_camera.m_height = ground + 2.0; // 땅속으로 들어가지 않게
		m_camera.Update(m_frame);
		m_drawnCamera = m_camera;
		m_pixelsPerRadian = height / (2.0 * std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad));

		// 화면 네 변을 지나는 평면
		double tangent = std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad), side = tangent * m_camera.m_aspect;
		m_viewVolume.count = 5;
		m_viewVolume.planes[0] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * side + m_camera.m_right)), 0.0f);
		m_viewVolume.planes[1] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * side - m_camera.m_right)), 0.0f);
		m_viewVolume.planes[2] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * tangent + m_camera.m_up)), 0.0f);
		m_viewVolume.planes[3] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * tangent - m_camera.m_up)), 0.0f);
		m_viewVolume.planes[4] = glm::vec4(glm::vec3(m_camera.m_forward), 0.0f);

		m_terrainRequests.clear(); m_buildingRequests.clear(); m_imageRequests.clear(); m_factsRequests.clear();
		m_drawnStyles = m_styles.GetRevision();
		SelectTerrain(m_viewVolume, m_visibleTerrain, true);
		SelectBuildings(m_viewVolume, m_visibleBuildings, true);
		m_terrainQueue.SetRequests(m_terrainRequests);
		m_buildingQueue.SetRequests(m_buildingRequests);
		m_imageQueue.SetRequests(m_imageRequests);

		UpdateSun();
		UpdateProjection(width, height);
		// 그림자는 해가 떠 있고 땅이 가까이 있을 때만
		const bool isShadow = m_settings.isShowShadow && m_uniforms.sunColor.x > 0.01f && m_nearest < 12000.0f;
		if (isShadow) {
			// 화면 네 모서리가 모두 땅에 닿으면 가장 먼 모서리까지만 그림자를 만듦
			double range = std::clamp(m_nearest * 4.0, 3000.0, 30000.0), corner = 0.0;
			for (int32_t i = 0; i < 4; i++) {
				glm::dvec3 hit;
				if (!WorldCamera::HitSurface(m_frame, m_camera.m_eye, m_camera.GetRay(i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : -1.0), 0.0, hit)) { corner = 1.0e9; break; }
				corner = (std::max)(corner, glm::length(hit - m_camera.m_eye));
			}
			UpdateCascades((std::min)(range, corner * 1.02));
		}
		m_uniforms.cascadeTexel.w = isShadow ? 1.0f : 0.0f;
		glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_uniformBuffer);
		glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(m_uniforms), &m_uniforms);

		glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
		glEnable(GL_DEPTH_TEST); glDepthMask(GL_TRUE);
		glEnable(GL_CULL_FACE); glCullFace(GL_BACK); glFrontFace(GL_CCW);

		if (isShadow) {
			glBindFramebuffer(GL_FRAMEBUFFER, m_shadowTarget);
			glViewport(0, 0, kShadowSize, kShadowSize);
			glDepthFunc(GL_LESS); glClearDepthf(1.0f);
			glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(2.0f, 2.0f);
			for (int32_t i = 0; i < m_cascadeCount; i++) {
				glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, m_shadowMap, 0, i);
				glClear(GL_DEPTH_BUFFER_BIT);
				SelectTerrain(m_cascades[i].volume, m_shadowTerrain[i], false);
				SelectBuildings(m_cascades[i].volume, m_shadowBuildings[i], false);
				m_terrainShadow.Use(); m_terrainShadow.Set("u_shadowMatrix", m_cascades[i].render); m_terrainShadow.Set("u_heights", 0);
				DrawTerrain(m_terrainShadow, m_shadowTerrain[i], true);
				m_buildingShadow.Use(); m_buildingShadow.Set("u_shadowMatrix", m_cascades[i].render);
				DrawBuildings(m_buildingShadow, m_shadowBuildings[i], true);
				m_objects.DrawShapes(&m_cascades[i].render);
			}
			glDisable(GL_POLYGON_OFFSET_FILL);
		}
		// 색칠할 속성은 화면 밖에서 그림자만 드리우는 건물도 필요하므로 그림자까지 고른 뒤에 요청
		std::sort(m_factsRequests.begin(), m_factsRequests.end(), [](const auto& a, const auto& b) { return a.key.GetId() != b.key.GetId() ? a.key.GetId() < b.key.GetId() : a.priority < b.priority; });
		m_factsRequests.erase(std::unique(m_factsRequests.begin(), m_factsRequests.end(), [](const auto& a, const auto& b) { return a.key.GetId() == b.key.GetId(); }), m_factsRequests.end());
		m_factsQueue.SetRequests(m_factsRequests);
		m_isIdle = m_terrainRequests.empty() && m_buildingRequests.empty() && m_imageRequests.empty() && m_factsRequests.empty();

		ResizeTargets(width, height);
		glDisable(GL_POLYGON_OFFSET_FILL);
		glBindFramebuffer(GL_FRAMEBUFFER, m_sceneTarget);
		glViewport(0, 0, width, height);
		if (m_isReversedZ) s_clipControl(kLowerLeft, kZeroToOne);
		glClearDepthf(m_isReversedZ ? 0.0f : 1.0f);
		glDepthFunc(m_isReversedZ ? GL_GREATER : GL_LESS);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D_ARRAY, m_shadowMap);
		m_objects.DrawShapes(nullptr);
		DrawBuildings(m_buildingProgram, m_visibleBuildings, false);
		DrawTerrain(m_terrainProgram, m_visibleTerrain, false);
		DrawPoles();

		// 하늘은 아무것도 그려지지 않은 픽셀에만
		glDepthFunc(m_isReversedZ ? GL_GEQUAL : GL_LEQUAL); glDepthMask(GL_FALSE);
		m_skyProgram.Use(); m_skyProgram.Set("u_farDepth", m_isReversedZ ? 0.0f : 1.0f); m_skyProgram.Set("u_shadowMap", 3);
		glBindVertexArray(m_emptyVao);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		DrawAmbient(width, height);
		DrawSelection();
		m_objects.DrawOverlay(width, height);
		glDepthMask(GL_TRUE);
		if (m_isReversedZ) s_clipControl(kLowerLeft, kNegativeOneToOne);

		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_sceneTarget); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_resolveTarget);
		glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_resolveTarget); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
		glBlitFramebuffer(0, 0, width, height, x, y, x + width, y + height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);

		// 편집 화면이 쓰는 상태로 되돌림
		glBindVertexArray(0); glActiveTexture(GL_TEXTURE0);
		glDisable(GL_CULL_FACE); glDepthFunc(GL_LESS); glClearDepthf(1.0f);
		glEnable(GL_POLYGON_OFFSET_FILL); glPolygonOffset(1.0f, 1.0f);

		int64_t terrainBytes = static_cast<int64_t>(m_terrain.size()) * (kGridStride * kGridStride * 2 + kGridSize * kGridSize * 2);
		PerfStats::Get().m_tileMemoryBytes = m_imageBytes + m_buildingBytes + terrainBytes;
		PerfStats::Get().m_extra = "terrain " + std::to_string(m_visibleTerrain.size()) + " building " + std::to_string(m_visibleBuildings.size()) + " near " + std::to_string(m_nearest) + " far " + std::to_string(m_farthest);
		RemoveOldTiles();
	}
#pragma endregion

#pragma region 고르기

	float WorldScene::GetGroundHeight(double longitude, double latitude) const
	{
		if (std::abs(latitude) > 85.05) return GetPoleHeight(longitude, latitude);
		glm::dvec2 position = Geo::LonLatToTile({ longitude, latitude }, kTerrainMaxZoom);
		TileKey found, key{ kTerrainMaxZoom, static_cast<int32_t>(std::floor(position.x)), static_cast<int32_t>(std::floor(position.y)) };
		const TerrainEntry* terrain = FindTerrain(key, found);
		if (!terrain) return 0.0f;
		double scale = std::ldexp(1.0, found.z - kTerrainMaxZoom);
		return InterpolateHeight(terrain->data->tile, position.x * scale - found.x, position.y * scale - found.y);
	}

	PickResult WorldScene::Pick(double ndcX, double ndcY) const { return Raycast(m_camera.m_eye, m_camera.GetRay(ndcX, ndcY), 1.0e8); }

	PickResult WorldScene::Raycast(const glm::dvec3& origin, const glm::dvec3& direction, double maxDistance) const
	{
		PickResult result;
		// 가장 높은 땅·건물보다 위에 있으면 그 높이까지 건너뜀
		double t = 0.0, limit = maxDistance;
		glm::dvec3 hit;
		const double ceiling = m_worldFile.empty() ? 3000.0 : 9000.0; // 가장 높은 산보다 위
		if (m_frame.ToLonLat(origin).z > ceiling) {
			if (!WorldCamera::HitSurface(m_frame, origin, direction, ceiling, hit)) return result;
			t = glm::length(hit - origin);
		}
		if (WorldCamera::HitSurface(m_frame, origin, direction, -100.0, hit)) limit = (std::min)(limit, glm::length(hit - origin));
		else limit = (std::min)(limit, t + 200000.0);
		const double start = t;

		// 지형: 땅에서 높이 떨어져 있을수록 크게 전진하고, 땅속으로 들어가면 절반씩 좁혀 만나는 점을 찾음
		auto above = [&](double at) { glm::dvec3 p = m_frame.ToLonLat(origin + direction * at); return p.z - GetGroundHeight(p.x, p.y); };
		double previous = t, groundAt = -1.0;
		for (int32_t i = 0; i < 4000 && t <= limit; i++) {
			double gap = above(t);
			if (gap <= 0.0) {
				double a = previous, b = t;
				for (int32_t j = 0; j < 24; j++) { double middle = (a + b) * 0.5; (above(middle) > 0.0 ? a : b) = middle; }
				groundAt = b;
				break;
			}
			previous = t;
			t += std::clamp(gap * 0.5, 1.0 + t * 0.0005, 2000.0);
		}
		double end = groundAt >= 0.0 ? groundAt : (std::min)(limit, start + 60000.0);
		if (groundAt >= 0.0) { result.isHit = true; result.distance = groundAt; }

		// 건물: 화면에 있는 타일에서 광선과 벽·지붕이 만나는 가장 가까운 점
		for (const DrawNode& node : m_visibleBuildings) {
			auto found = m_buildings.find(node.key.GetId());
			if (found == m_buildings.end() || !found->second.data) continue;
			const BuildingData& data = *found->second.data;
			double stop = result.isHit ? (std::min)(end, result.distance) : end, begin = start;
			glm::dvec3 boxHit;
			if (glm::dot(direction, m_frame.GetUp(m_frame.ToLonLat(origin))) < -1e-4 && WorldCamera::HitSurface(m_frame, origin, direction, data.maxHeight + 5.0, boxHit)) {
				glm::dvec3 toHit = boxHit - origin;
				if (glm::dot(toHit, direction) > 0.0 && m_frame.ToLonLat(origin).z > data.maxHeight + 5.0) begin = (std::max)(begin, glm::length(toHit));
			}
			if (begin >= stop) continue;
			auto local = [&](double at) {
				glm::dvec3 p = m_frame.ToLonLat(origin + direction * at);
				glm::dvec2 q = Geo::LonLatToTile(glm::dvec2(p), node.key.z);
				return glm::dvec3(q.x - node.key.x - 0.5, 0.5 - (q.y - node.key.y), p.z); // 타일 한 변 = 1, 북쪽이 +
			};
			// 타일 안을 지나는 구간만 남긴 뒤 직선으로 다룸
			const double range = data.tile.header.range;
			glm::dvec3 a = local(begin), b = local(stop);
			double low = 0.0, high = 1.0;
			for (int axis = 0; axis < 2; axis++) {
				double d = b[axis] - a[axis];
				if (std::abs(d) < 1e-12) { if (std::abs(a[axis]) > range) high = -1.0; continue; }
				double t0 = (-range - a[axis]) / d, t1 = (range - a[axis]) / d;
				low = (std::max)(low, (std::min)(t0, t1)); high = (std::min)(high, (std::max)(t0, t1));
			}
			if (low > high) continue;
			double from = begin + (stop - begin) * low, to = begin + (stop - begin) * high;
			a = local(from); b = local(to);
			const double unit = 32767.0 / range;
			glm::dvec2 p0 = glm::dvec2(a) * unit, delta = glm::dvec2(b - a) * unit;
			double best = 1.0 + 1e-9; uint32_t bestIndex = UINT32_MAX;
			size_t point = 0, ring = 0;
			for (uint32_t index = 0; index < data.tile.records.size(); index++) {
				const BuildingRecord& record = data.tile.records[index];
				const int16_t* position = &data.tile.positions[point * 2];
				const double roof = record.ground + record.height, base = record.lowest - 0.5;
				if (!m_styles.IsDefault() && m_styles.GetStyle(record, found->second.facts.empty() ? nullptr : &found->second.facts[index]).a == BuildingStyles::kHidden) { // 숨긴 건물은 지나감
					point += record.vertexCount; ring += record.ringCount;
					continue;
				}
				double roofAt = std::abs(b.z - a.z) > 1e-9 ? (roof - a.z) / (b.z - a.z) : -1.0;
				glm::dvec2 roofPoint = p0 + delta * roofAt;
				bool isInside = false; uint32_t first = 0;
				for (uint32_t r = 0; r < record.ringCount; r++) {
					uint32_t count = data.tile.ringSizes[ring + r];
					for (uint32_t i = 0; i < count; i++) {
						glm::dvec2 e0(position[(first + i) * 2], position[(first + i) * 2 + 1]), e1(position[(first + (i + 1) % count) * 2], position[(first + (i + 1) % count) * 2 + 1]), edge = e1 - e0;
						if ((e0.y > roofPoint.y) != (e1.y > roofPoint.y) && roofPoint.x < e0.x + edge.x * (roofPoint.y - e0.y) / edge.y) isInside = !isInside;
						double cross = delta.x * edge.y - delta.y * edge.x;
						if (std::abs(cross) < 1e-9) continue;
						glm::dvec2 offset = e0 - p0;
						double along = (offset.x * edge.y - offset.y * edge.x) / cross, across = (offset.x * delta.y - offset.y * delta.x) / cross;
						if (along < 0.0 || along >= best || across < 0.0 || across > 1.0) continue;
						double z = a.z + (b.z - a.z) * along;
						if (z >= base && z <= roof) { best = along; bestIndex = index; }
					}
					first += count;
				}
				if (isInside && roofAt >= 0.0 && roofAt < best) { best = roofAt; bestIndex = index; }
				point += record.vertexCount; ring += record.ringCount;
			}
			if (bestIndex == UINT32_MAX) continue;
			result.isHit = result.isBuilding = true;
			result.distance = from + (to - from) * best;
			result.tile = node.key; result.buildingIndex = bestIndex; result.building = data.tile.records[bestIndex];
		}
		if (result.isHit) result.lonLat = m_frame.ToLonLat(origin + direction * result.distance);
		return result;
	}

	// 고른 건물의 면과 모서리를 따로 만들어 강조
	void WorldScene::Select(const PickResult& pick)
	{
		m_selected = pick;
		m_selectTriangles = m_selectLines = 0;
		ReDraw();
		auto found = m_buildings.find(pick.tile.GetId());
		if (!pick.isBuilding || found == m_buildings.end() || !found->second.data) return;
		const BuildingTile& tile = found->second.data->tile;
		size_t point = 0, ring = 0, index = 0;
		for (uint32_t i = 0; i < pick.buildingIndex; i++) { point += tile.records[i].vertexCount; ring += tile.records[i].ringCount; index += tile.records[i].indexCount; }
		const BuildingRecord& record = tile.records[pick.buildingIndex];
		const float scale = tile.header.range / 32767.0f, roof = record.ground + record.height, base = record.lowest;
		auto at = [&](uint32_t i, float height) { return glm::vec3(tile.positions[(point + i) * 2] * scale, tile.positions[(point + i) * 2 + 1] * scale, height); };
		std::vector<glm::vec3> triangles, lines;
		for (uint32_t i = 0; i < record.indexCount; i++) triangles.push_back(at(tile.indices[index + i], roof));
		uint32_t first = 0;
		for (uint32_t r = 0; r < record.ringCount; r++) {
			uint32_t count = tile.ringSizes[ring + r];
			for (uint32_t i = 0; i < count; i++) {
				uint32_t a = first + i, b = first + (i + 1) % count;
				for (const glm::vec3& v : { at(a, base), at(b, base), at(b, roof), at(a, base), at(b, roof), at(a, roof) }) triangles.push_back(v);
				for (const glm::vec3& v : { at(a, roof), at(b, roof), at(a, base), at(a, roof) }) lines.push_back(v);
			}
			first += count;
		}
		m_selectTriangles = static_cast<int32_t>(triangles.size()); m_selectLines = static_cast<int32_t>(lines.size());
		triangles.insert(triangles.end(), lines.begin(), lines.end());
		if (!m_selectVao) { glGenVertexArrays(1, &m_selectVao); glGenBuffers(1, &m_selectBuffer); }
		glBindVertexArray(m_selectVao); glBindBuffer(GL_ARRAY_BUFFER, m_selectBuffer);
		glBufferData(GL_ARRAY_BUFFER, triangles.size() * sizeof(glm::vec3), triangles.data(), GL_DYNAMIC_DRAW);
		glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
		glBindVertexArray(0);
	}
#pragma endregion
}
