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
		constexpr int32_t kShadowSize       = 2048;                  // 그림자 맵 한 변 (픽셀)
		constexpr int32_t kImageMaxZoom     = 19;                    // 가장 자세한 지도 그림
		constexpr double  kUploadBudgetMs   = 4.0;                   // 한 프레임에 GPU로 올리는 데 쓰는 시간
		constexpr int64_t kImageBudget      = 320ll << 20;           // 지도 그림이 쓰는 GPU 메모리 한도 (바이트)
		constexpr int64_t kBuildingBudget   = 512ll << 20;           // 건물 정점과 인덱스가 쓰는 GPU 메모리 한도 (바이트)
		constexpr size_t  kTerrainBudget    = 1500;                  // 지형 타일 한도 (장)
		constexpr float   kBuildingRange[4] = { 24000.0f, 11000.0f, 5500.0f, 2600.0f }; // 줌 12~15 건물 타일을 그리는 거리
		constexpr float   kCasterDistance   = 2500.0f;               // 화면 밖에서 그림자를 드리울 수 있는 거리

		typedef void (GL_APIENTRY* ClipControl)(GLenum origin, GLenum depth);
		ClipControl s_clipControl = nullptr; // 확장이 없으면 nullptr

		// EXT_clip_control 상수
		constexpr GLenum kLowerLeft        = 0x8CA1;
		constexpr GLenum kNegativeOneToOne = 0x935E; // 깊이 -1~1 (GLES 기본)
		constexpr GLenum kZeroToOne        = 0x935F; // 깊이 0~1

		// 시간 간격을 재는 현재 시각 (초)
		double GetNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
	}

	// 셰이더와 GPU 자원을 만들고 타일 읽기를 시작
	bool WorldScene::Initialize(const std::wstring& tileFile, const std::wstring& worldFile, const std::wstring& apiKey)
	{
		auto getTilePath = [](const std::wstring& path) { // 쓸 수 있는 타일 파일이면 UTF-8 경로, 아니면 빈 글자
			if (path.empty() || !std::filesystem::exists(path)) return std::string();
			std::u8string utf8 = std::filesystem::absolute(path).u8string(); // 작업 폴더가 바뀌어도 찾을 수 있게 전체 경로로 기억
			std::string text(reinterpret_cast<const char*>(utf8.data()), utf8.size());
			if (HasTiles(text)) return text;
			Log("타일 파일을 읽을 수 없음: " + text);
			return std::string();
		};
		m_tileFile = getTilePath(tileFile);
		if (m_tileFile.empty()) return false;
		m_worldFile = getTilePath(worldFile);
		m_apiKey    = apiKey;

		if (HasExtension("GL_EXT_clip_control")) s_clipControl = reinterpret_cast<ClipControl>(eglGetProcAddress("glClipControlEXT"));
		m_isReversedZ = s_clipControl != nullptr;
		Log(std::string("GPU: ") + reinterpret_cast<const char*>(glGetString(GL_RENDERER)) + (m_isReversedZ ? " / 거꾸로 된 깊이 사용" : " / 일반 깊이 사용"));

		// 셰이더
		bool isOk = m_terrainProgram.Create("terrain.vert", "terrain.frag") && m_buildingProgram.Create("building.vert", "building.frag")
			&& m_terrainShadow.Create("terrain.vert", "empty.frag", "#define SHADOW\n")
			&& m_buildingShadow.Create("building.vert", "empty.frag", "#define SHADOW\n")
			&& m_skyProgram.Create("sky.vert", "sky.frag") && m_selectProgram.Create("select.vert", "select.frag")
			&& m_poleProgram.Create("pole.vert", "terrain.frag")
			&& m_ambientProgram.Create("screen.vert", "ao.frag") && m_ambientApply.Create("screen.vert", "ao_apply.frag") && m_objects.Create();
		if (!isOk) return false;

		glGenBuffers(1, &m_uniformBuffer);
		glBindBuffer(GL_UNIFORM_BUFFER, m_uniformBuffer);
		glBufferData(GL_UNIFORM_BUFFER, sizeof(FrameUniforms), nullptr, GL_DYNAMIC_DRAW);
		glGenVertexArrays(1, &m_emptyVao);

		// 건물 색이 없을 때 쓰는 흰 그림과 높이 0m의 평평한 바다
		auto makeTexture = [](GLuint& texture, GLenum internalFormat, int32_t size, GLenum format, GLenum type, const void* data) {
			glGenTextures(1, &texture);
			glBindTexture(GL_TEXTURE_2D, texture);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, size, size, 0, format, type, data);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		};
		const uint32_t whitePixel    = 0xFFFFFFFF;
		const uint8_t  flatNormal[2] = { 128, 128 }; // 기울기 없음
		std::vector<uint16_t> seaHeights(kGridStride * kGridStride, PackHeight(0.0f));
		makeTexture(m_whiteTexture, GL_RGBA8, 1, GL_RGBA, GL_UNSIGNED_BYTE, &whitePixel);
		makeTexture(m_seaNormals, GL_RG8, 1, GL_RG, GL_UNSIGNED_BYTE, flatNormal);
		makeTexture(m_seaHeights, GL_R16UI, kGridStride, GL_RED_INTEGER, GL_UNSIGNED_SHORT, seaHeights.data());

		// 그림자 맵 (단계마다 한 장)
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

		// 타일을 읽는 스레드 시작
		m_heights.Initialize(m_tileFile, m_worldFile, m_isHeightsFlat);
		CreateGrids();
		CreatePoles();
		m_downloads = std::make_shared<Downloads>();
		m_terrainQueue.Start(3, [this, isFlat = m_isFlat] { return MakeTerrainLoader(m_tileFile, m_worldFile, isFlat); });
		m_buildingQueue.Start(3, [this, isFlat = m_isFlat] { return MakeBuildingLoader(m_tileFile, isFlat); });
		m_imageQueue.Start(8, [this] { return MakeImageLoader(m_apiKey, m_worldFile, m_downloads); });
		m_isReady = true;
		return true;
	}

	// 건물 타일을 모두 버리고 처음부터 다시 읽음
	void WorldScene::ReloadBuildings()
	{
		if (!m_isReady) return;
		Select({});
		m_buildingQueue.Stop();
		m_factsQueue.Stop();
		for (auto& [id, entry] : m_buildings) Release(entry);
		m_buildings.clear();
		m_buildingBytes = 0;
		m_visibleBuildings.clear();
		m_buildingQueue.Start(3, [this, isFlat = m_isFlat] { return MakeBuildingLoader(m_tileFile, isFlat); });
		SetFactsReader(m_factsReader);
		ReDraw();
	}

	// 지형 타일과 극지방을 모두 버리고 처음부터 다시 읽음
	void WorldScene::ReloadTerrain()
	{
		m_terrainQueue.Stop();
		for (auto& [id, entry] : m_terrain) {
			glDeleteTextures(1, &entry.heights);
			glDeleteTextures(1, &entry.normals);
		}
		m_terrain.clear();
		ReleasePoles();
		CreatePoles();
		m_terrainQueue.Start(3, [this, isFlat = m_isFlat] { return MakeTerrainLoader(m_tileFile, m_worldFile, isFlat); });
		ReDraw();
	}

	// 땅 높이 읽기. 높낮이 설정을 바꾼 바로 뒤에 불러도 맞는 높이를 돌려줌
	HeightReader& WorldScene::GetHeights()
	{
		if (m_isHeightsFlat == m_settings.isShowRelief) {
			m_isHeightsFlat = !m_settings.isShowRelief;
			m_heights.Initialize(m_tileFile, m_worldFile, m_isHeightsFlat);
		}
		return m_heights;
	}

	std::wstring WorldScene::GetImageError() const
	{
		for (const ShownImage& shown : m_shownImages) {
			const std::wstring error = m_downloads->GetError(shown.number);
			if (!error.empty()) return error;
		}
		return L"";
	}

	std::wstring WorldScene::GetCredits() const
	{
		std::vector<std::wstring> credits;
		for (const ShownImage& shown : m_shownImages) {
			if (!shown.source->credit.empty() && std::find(credits.begin(), credits.end(), shown.source->credit) == credits.end())
				credits.push_back(shown.source->credit);
		}
		std::wstring text;
		for (const std::wstring& credit : credits) text += (text.empty() ? L"" : L", ") + credit;
		return text;
	}

	// 속성을 읽는 방법을 바꾸고 읽기 스레드를 다시 시작
	void WorldScene::SetFactsReader(FactsReader read)
	{
		m_factsQueue.Stop();
		m_factsReader = std::move(read);
		if (m_factsReader) m_factsQueue.Start(4, [this] { return MakeFactsLoader(m_tileFile, m_factsReader); });
	}

	// 건물 타일의 GPU 자원 해제
	void WorldScene::Release(BuildingEntry& entry)
	{
		glDeleteVertexArrays(1, &entry.vao);
		glDeleteBuffers(1, &entry.vertexBuffer);
		glDeleteBuffers(1, &entry.indexBuffer);
		glDeleteTextures(1, &entry.styles);
	}

	// 스레드를 멈추고 GPU 자원을 모두 해제
	void WorldScene::Shutdown()
	{
		if (!m_isReady) return;
		m_isReady = false;
		m_downloads->Cancel(); // 응답을 기다리느라 창이 늦게 닫히지 않게 함
		m_terrainQueue.Stop();
		m_buildingQueue.Stop();
		m_imageQueue.Stop();
		m_factsQueue.Stop();
		for (auto& [id, entry] : m_terrain) {
			glDeleteTextures(1, &entry.heights);
			glDeleteTextures(1, &entry.normals);
		}
		for (auto& [id, entry] : m_buildings) Release(entry);
		for (auto& [id, entry] : m_images) glDeleteTextures(1, &entry.texture);
		m_terrain.clear();
		m_buildings.clear();
		m_images.clear();
		m_patches.clear();
		for (Grid& grid : m_grids) {
			glDeleteVertexArrays(1, &grid.vao);
			glDeleteBuffers(1, &grid.vertexBuffer);
			glDeleteBuffers(1, &grid.indexBuffer);
		}
		m_objects.Destroy();
		ReleasePoles();
		const GLuint textures[]      = { m_whiteTexture, m_seaHeights, m_seaNormals, m_resolveColor, m_shadowMap, m_depthMap, m_ambientMap };
		const GLuint targets[]       = { m_sceneTarget, m_resolveTarget, m_shadowTarget, m_depthTarget, m_ambientTarget };
		const GLuint renderbuffers[] = { m_sceneColor, m_sceneDepth };
		const GLuint buffers[]       = { m_uniformBuffer, m_selectBuffer };
		const GLuint vaos[]          = { m_emptyVao, m_selectVao };
		glDeleteTextures(7, textures);
		glDeleteFramebuffers(5, targets);
		glDeleteRenderbuffers(2, renderbuffers);
		glDeleteBuffers(2, buffers);
		glDeleteVertexArrays(2, vaos);
		for (Program* program : { &m_terrainProgram, &m_buildingProgram, &m_terrainShadow, &m_buildingShadow, &m_skyProgram, &m_selectProgram,
			&m_poleProgram, &m_ambientProgram, &m_ambientApply }) program->Destroy();
	}

	// 카메라가 평면 지도에 없는 곳에 있으면 한국으로 옮김
	void WorldScene::ReturnToKorea()
	{
		const bool isOutside = m_camera.m_longitude < 113.0 || m_camera.m_longitude > 145.0
			|| m_camera.m_latitude < 23.0 || m_camera.m_latitude > 48.0;
		if (!isOutside) return;
		m_camera.m_longitude = 127.8;
		m_camera.m_latitude  = 36.0;
		m_camera.m_height    = 900000.0;
		m_camera.m_heading   = m_camera.m_tilt = 0.0;
	}

	// 바뀐 설정을 좌표계와 카메라에 반영
	void WorldScene::ApplySettings()
	{
		if (m_frame.m_isGlobe != m_settings.isGlobe) {
			m_frame.m_isGlobe = m_settings.isGlobe;
			m_patches.clear();
			m_visibleBuildings.clear();
			m_visibleTerrain.clear();
			if (!m_frame.m_isGlobe) ReturnToKorea();
		}
		if (m_isReady && m_isFlat == m_settings.isShowRelief) {
			m_isFlat = !m_settings.isShowRelief;
			ReloadTerrain();
			ReloadBuildings();
		}
		if (!m_frame.m_isGlobe) m_camera.m_height = (std::min)(m_camera.m_height, 2.0e6);
		m_camera.Update(m_frame);
		ReDraw();
	}

	// 한 변이 1, 2, 4 ... 64칸인 격자와 옆 타일과의 틈을 가리는 치마
	void WorldScene::CreateGrids()
	{
		for (int32_t level = 0; level < 7; level++) {
			const int32_t cells = 1 << level;
			const int32_t side  = cells + 1; // 한 변의 정점 수
			std::vector<glm::vec3> vertices;
			std::vector<uint16_t> indices;

			// 격자 (z가 1이면 치마의 아래쪽 정점)
			for (int32_t y = 0; y < side; y++) {
				for (int32_t x = 0; x < side; x++) vertices.push_back({ static_cast<float>(x) / cells, static_cast<float>(y) / cells, 0.0f });
			}
			auto addTriangle = [&](int32_t vertex0, int32_t vertex1, int32_t vertex2) {
				for (int32_t vertexIndex : { vertex0, vertex1, vertex2 }) indices.push_back(static_cast<uint16_t>(vertexIndex));
			};
			for (int32_t y = 0; y < cells; y++) {
				for (int32_t x = 0; x < cells; x++) {
					int32_t topLeft     = y * side + x;
					int32_t topRight    = topLeft + 1;
					int32_t bottomLeft  = topLeft + side;
					int32_t bottomRight = bottomLeft + 1;
					addTriangle(topLeft, bottomLeft, bottomRight); // 대각선은 왼쪽 위 - 오른쪽 아래
					addTriangle(topLeft, bottomRight, topRight);
				}
			}

			// 치마: first부터 step씩 건너뛰며 한 변을 따라감
			auto addSkirt = [&](int32_t first, int32_t step) {
				for (int32_t i = 0; i < side; i++) {
					glm::vec3 vertex = vertices[first + i * step];
					vertex.z = 1.0f;
					vertices.push_back(vertex);
				}
				int32_t low = static_cast<int32_t>(vertices.size()) - side; // 방금 넣은 아래쪽 정점의 시작 번호
				for (int32_t i = 0; i < cells; i++) {
					int32_t current = first + i * step;
					int32_t next    = first + (i + 1) * step;
					addTriangle(current, low + i, low + i + 1);
					addTriangle(current, low + i + 1, next);
				}
			};
			addSkirt(side * cells, 1);        // 남쪽 (서 -> 동)
			addSkirt(side * side - 1, -side); // 동쪽 (남 -> 북)
			addSkirt(cells, -1);              // 북쪽 (동 -> 서)
			addSkirt(0, side);                // 서쪽 (북 -> 남)

			// GPU로 올리기
			Grid& grid = m_grids[level];
			grid.indexCount = static_cast<int32_t>(indices.size());
			glGenVertexArrays(1, &grid.vao);
			glBindVertexArray(grid.vao);
			glGenBuffers(1, &grid.vertexBuffer);
			glBindBuffer(GL_ARRAY_BUFFER, grid.vertexBuffer);
			glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(glm::vec3), vertices.data(), GL_STATIC_DRAW);
			glGenBuffers(1, &grid.indexBuffer);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, grid.indexBuffer);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * 2, indices.data(), GL_STATIC_DRAW);
			glEnableVertexAttribArray(0);
			glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
		}
		glBindVertexArray(0);
	}

#pragma region 타일 읽기와 메모리

	// 읽기가 끝난 타일을 GPU로 올린다. 한 프레임에 정해진 시간만 써서 화면이 끊기지 않게 함
	void WorldScene::ReceiveTiles()
	{
		const double endTime = GetNow() + kUploadBudgetMs / 1000.0;
		TileKey key;

		// 지형: 높이와 기울기 그림
		std::unique_ptr<TerrainData> terrain;
		while (GetNow() < endTime && m_terrainQueue.TakeResult(key, terrain)) {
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
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			};
			upload(entry.heights, GL_R16UI, kGridStride, GL_RED_INTEGER, GL_UNSIGNED_SHORT, GL_NEAREST, terrain->tile.heights.data());
			upload(entry.normals, GL_RG8, kGridSize, GL_RG, GL_UNSIGNED_BYTE, GL_LINEAR, terrain->normals.data());
			terrain->normals = {};
			entry.data = std::move(terrain);
		}

		// 건물: 정점과 인덱스
		std::unique_ptr<BuildingData> building;
		while (GetNow() < endTime && m_buildingQueue.TakeResult(key, building)) {
			BuildingEntry& entry = m_buildings[key.GetId()];
			entry.used = m_frameNumber;
			m_needRedraw = true;
			if (!building || building->indices.empty()) continue;
			entry.indexCount = static_cast<int32_t>(building->indices.size());
			glGenVertexArrays(1, &entry.vao);
			glBindVertexArray(entry.vao);
			glGenBuffers(1, &entry.vertexBuffer);
			glBindBuffer(GL_ARRAY_BUFFER, entry.vertexBuffer);
			glBufferData(GL_ARRAY_BUFFER, building->vertices.size() * sizeof(BuildingVertex), building->vertices.data(), GL_STATIC_DRAW);
			glGenBuffers(1, &entry.indexBuffer);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, entry.indexBuffer);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, building->indices.size() * 4, building->indices.data(), GL_STATIC_DRAW);
			auto setAttribute = [](GLuint location, GLint count, GLenum type, GLboolean isNormalized, size_t offset) {
				glEnableVertexAttribArray(location);
				glVertexAttribPointer(location, count, type, isNormalized, sizeof(BuildingVertex), reinterpret_cast<void*>(offset));
			};
			setAttribute(0, 2, GL_SHORT,          GL_TRUE,  offsetof(BuildingVertex, x));
			setAttribute(1, 2, GL_UNSIGNED_SHORT, GL_FALSE, offsetof(BuildingVertex, height));
			setAttribute(2, 2, GL_BYTE,           GL_FALSE, offsetof(BuildingVertex, normal));
			setAttribute(3, 2, GL_UNSIGNED_SHORT, GL_FALSE, offsetof(BuildingVertex, along)); // 벽을 따라 잰 거리, 건물 번호
			setAttribute(4, 2, GL_UNSIGNED_BYTE,  GL_FALSE, offsetof(BuildingVertex, random));
			glBindVertexArray(0);
			entry.bytes = building->vertices.size() * sizeof(BuildingVertex) + building->indices.size() * 4;
			m_buildingBytes += entry.bytes;
			// 화면용은 GPU에만 남기고, 외곽선은 고르기·충돌 계산용으로 남김
			building->vertices = {};
			building->indices  = {};
			entry.data = std::move(building);
		}

		// 건물 속성
		std::unique_ptr<std::vector<BuildingFacts>> facts;
		while (GetNow() < endTime && m_factsQueue.TakeResult(key, facts)) {
			auto found = m_buildings.find(key.GetId());
			if (found == m_buildings.end() || !found->second.data) continue; // 그사이 지워진 타일
			facts->resize(found->second.data->tile.records.size());
			found->second.facts = std::move(*facts);
			found->second.stylesRevision = 0; // 색을 다시 정함
			m_needRedraw = true;
		}

		// 지도 그림
		std::unique_ptr<ImageData> image;
		while (GetNow() < endTime && m_imageQueue.TakeResult(key, image)) {
			ImageEntry& entry = m_images[key.GetId()];
			entry.used = m_frameNumber;
			m_needRedraw = true;
			if (!image) { // 받지 못함. 1분 뒤에 다시 받음
				entry.failedAt = GetNow();
				if (m_retryAt < 0.0) m_retryAt = GetNow() + 61.0;
				continue;
			}
			if (image->width <= 0) continue; // 서버에 없는 그림
			static const float anisotropy = [] { // 비스듬히 볼 때 덜 흐리게 하는 정도 (최대 8)
				GLfloat value = 1.0f;
				if (HasExtension("GL_EXT_texture_filter_anisotropic")) glGetFloatv(0x84FF, &value); // GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
				return (std::min)(value, 8.0f);
			}();
			int32_t levels = 1; // 밉맵 단계 수
			while (((std::max)(image->width, image->height) >> levels) > 0) levels++;
			glGenTextures(1, &entry.texture);
			glBindTexture(GL_TEXTURE_2D, entry.texture);
			glTexStorage2D(GL_TEXTURE_2D, levels, GL_RGBA8, image->width, image->height);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, image->width, image->height, GL_RGBA, GL_UNSIGNED_BYTE, image->pixels.data());
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			if (anisotropy > 1.0f) glTexParameterf(GL_TEXTURE_2D, 0x84FE, anisotropy); // GL_TEXTURE_MAX_ANISOTROPY_EXT
			entry.bytes = static_cast<int64_t>(image->width) * image->height * 4 * 4 / 3; // 밉맵까지 1/3 더
			m_imageBytes += entry.bytes;
		}
	}

	// 정해 둔 메모리를 넘으면 오래 쓰지 않은 타일부터 지운다
	void WorldScene::RemoveOldTiles()
	{
		if (m_frameNumber % 30 != 0) return;
		auto removeOld = [this](auto& entries, auto isOver, auto release) { // 최근 60프레임 안에 쓴 것은 남김
			if (!isOver()) return;
			std::vector<std::pair<uint64_t, int64_t>> order; // 마지막으로 쓴 프레임, 타일 번호
			for (auto& [id, entry] : entries) if (entry.used + 60 < m_frameNumber) order.push_back({ entry.used, id });
			std::sort(order.begin(), order.end());
			for (auto& [used, id] : order) {
				if (!isOver()) break;
				release(entries[id]);
				entries.erase(id);
			}
		};
		removeOld(m_images, [this] { return m_imageBytes > kImageBudget || m_images.size() > 20000; }, [this](ImageEntry& entry) {
			glDeleteTextures(1, &entry.texture);
			m_imageBytes -= entry.bytes;
		});
		removeOld(m_terrain, [this] { return m_terrain.size() > kTerrainBudget; }, [](TerrainEntry& entry) {
			glDeleteTextures(1, &entry.heights);
			glDeleteTextures(1, &entry.normals);
		});
		removeOld(m_buildings, [this] { return m_buildingBytes > kBuildingBudget || m_buildings.size() > 20000; }, [this](BuildingEntry& entry) {
			Release(entry);
			m_buildingBytes -= entry.bytes;
		});
		if (m_patches.size() > 20000) { // 그릴 목록이 patch를 가리키므로 함께 비우고, 다시 그려서 채움
			m_patches.clear();
			m_visibleTerrain.clear();
			m_visibleBuildings.clear();
			ReDraw();
		}
	}

	// 타일의 위치와 굽은 모양. 처음 쓸 때 계산해 기억함
	const TilePatch& WorldScene::GetPatch(const TileKey& key)
	{
		NodeInfo& node = m_patches[key.GetId()];
		if (node.patch.meters == 0.0) node.patch = m_frame.MakePatch(key);
		return node.patch;
	}

	// 자신이나 가장 가까운 상위 타일의 지형. 바다거나 아직 읽은 것이 없으면 nullptr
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

	// 타일의 기준점 9개를 두 높이에서 모두 감싸는 기울어진 상자
	WorldScene::Box WorldScene::MakeBox(const TilePatch& patch, float minHeight, float maxHeight) const
	{
		Box box;
		box.axis[2] = glm::normalize(patch.ups[4]);
		box.axis[0] = glm::normalize(patch.points[5] - patch.points[3]);
		box.axis[0] = glm::normalize(box.axis[0] - box.axis[2] * glm::dot(box.axis[0], box.axis[2]));
		box.axis[1] = glm::cross(box.axis[2], box.axis[0]);
		glm::vec3 low(1e30f), high(-1e30f);
		for (int i = 0; i < 9; i++) {
			for (float height : { minHeight, maxHeight }) {
				glm::vec3 position = patch.points[i] + patch.ups[i] * height;
				glm::vec3 projected(glm::dot(position, box.axis[0]), glm::dot(position, box.axis[1]), glm::dot(position, box.axis[2]));
				low  = glm::min(low, projected);
				high = glm::max(high, projected);
			}
		}
		if (m_frame.m_isGlobe) high.z += static_cast<float>(patch.meters * patch.meters / (32.0 * Geo::kSemiMajor)); // 기준점 사이로 볼록 나온 부분
		glm::vec3 middle = (low + high) * 0.5f;
		box.half = (high - low) * 0.5f;
		box.center = glm::vec3(patch.origin - m_camera.m_eye) + box.axis[0] * middle.x + box.axis[1] * middle.y + box.axis[2] * middle.z;
		return box;
	}

	// 타일이 volume 안에 있고 지평선에 가리지 않는지. distance에는 카메라와 타일 상자 사이의 거리를 넣음
	bool WorldScene::IsNodeVisible(const TileKey& key, const TilePatch& patch, float minHeight, float maxHeight, const CullVolume& volume,
		float& distance, float widen) const
	{
		Box box = MakeBox(patch, minHeight, maxHeight);
		box.half.x *= widen;
		box.half.y *= widen;
		glm::vec3 outside(0.0f); // 상자 밖으로 벗어난 거리 (축마다)
		for (int i = 0; i < 3; i++) outside[i] = (std::max)(std::abs(glm::dot(box.center, box.axis[i])) - box.half[i], 0.0f);
		distance = glm::length(outside);
		if (m_frame.m_isGlobe && key.z < 3) return true; // 지구를 크게 덮는 타일은 상자로 나타낼 수 없음
		for (int32_t i = 0; i < volume.count; i++) {
			glm::vec3 normal(volume.planes[i]);
			float reach = std::abs(glm::dot(normal, box.axis[0])) * box.half.x + std::abs(glm::dot(normal, box.axis[1])) * box.half.y
				+ std::abs(glm::dot(normal, box.axis[2])) * box.half.z; // 상자가 평면 쪽으로 뻗은 길이
			if (glm::dot(normal, box.center) + volume.planes[i].w + reach < 0.0f) return false;
		}
		if (m_frame.m_isGlobe) { // 지평선 너머: 타원체를 구로 바꾼 공간에서 지구에 가려지는지 확인
			// 기준점 9개만 보면 넓은 타일 한가운데 있을 때 놓치므로 타일 안에서 카메라와 가장 가까운 지점을 먼저 확인
			glm::dvec2 northWest = Geo::TileToLonLat({ key.x * 1.0, key.y * 1.0 }, key.z);
			glm::dvec2 southEast = Geo::TileToLonLat({ key.x + 1.0, key.y + 1.0 }, key.z);
			double middle    = (northWest.x + southEast.x) * 0.5; // 가운데 경도
			double halfWidth = (southEast.x - northWest.x) * 0.5;
			glm::dvec3 closest(middle + std::clamp(std::remainder(m_camera.m_longitude - middle, 360.0), -halfWidth, halfWidth),
				std::clamp(m_camera.m_latitude, southEast.y, northWest.y), maxHeight + 100.0);
			bool isHidden = IsBeyondHorizon(m_frame.ToWorld(closest));
			for (int i = 0; i < 9 && isHidden; i++) {
				isHidden = IsBeyondHorizon(patch.origin + glm::dvec3(patch.points[i] + patch.ups[i] * (maxHeight + 100.0f)));
			}
			if (isHidden) return false;
		}
		return true;
	}

	// 타원체를 반지름 1인 구로 바꾼 공간에서, 시선이 구에 막히는지 확인
	bool WorldScene::IsBeyondHorizon(const glm::dvec3& world) const
	{
		const glm::dvec3 scale(1.0 / Geo::kSemiMajor, 1.0 / Geo::kSemiMajor, 1.0 / (Geo::kSemiMajor * (1.0 - Geo::kFlattening)));
		glm::dvec3 eye      = m_camera.m_eye * scale;
		glm::dvec3 toTarget = world * scale - eye;
		double horizon = glm::dot(eye, eye) - 1.0; // 지평선까지 거리의 제곱
		double along   = -glm::dot(toTarget, eye);
		return horizon > 0.0 && along > horizon && along * along > horizon * glm::dot(toTarget, toTarget);
	}

	// 타일 고르기를 시작할 가장 넓은 타일들
	std::vector<TileKey> WorldScene::GetRootTiles() const
	{
		if (m_frame.m_isGlobe) return { { 0, 0, 0 } };
		std::vector<TileKey> roots; // 평면은 한국 둘레만 (경도 112~146도, 위도 22~49도)
		for (int32_t y = 11; y <= 13; y++) {
			for (int32_t x = 26; x <= 28; x++) roots.push_back({ 5, x, y });
		}
		return roots;
	}

	// 타일의 그림 한 점이 화면 한 픽셀보다 커지면 넷으로 나눈다. 가까운 곳은 작은 타일, 먼 곳은 큰 타일이 됨
	void WorldScene::SelectTerrain(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting)
	{
		nodes.clear();
		std::vector<TileKey> stack = GetRootTiles();
		const float splitRatio = static_cast<float>(m_pixelsPerRadian / 256.0 / 1.5 * m_settings.detail);
		if (isRequesting) m_retryAt = -1.0;
		const int32_t terrainMinZoom = m_worldFile.empty() ? kTerrainMinZoom : 0;
		while (!stack.empty()) {
			TileKey key = stack.back();
			stack.pop_back();
			if (!m_settings.IsInArea(key)) continue;
			const TilePatch& patch = GetPatch(key);
			TileKey foundKey;
			const TerrainEntry* terrain = FindTerrain(key, foundKey);
			float minHeight = terrain ? (std::min)(terrain->data->minHeight, 0.0f) : 0.0f;
			float maxHeight = terrain ? terrain->data->maxHeight : 0.0f;
			float distance;
			if (!IsNodeVisible(key, patch, minHeight, maxHeight, volume, distance)) continue;

			// 이 타일의 지형과 그림 요청
			if (isRequesting) {
				float priority = distance / static_cast<float>(patch.meters); // 작을수록 먼저
				if (key.z >= terrainMinZoom && key.z <= kTerrainMaxZoom) {
					auto entry = m_terrain.find(key.GetId());
					if (entry != m_terrain.end()) entry->second.used = m_frameNumber;
					else m_terrainRequests.push_back({ key, priority });
				}
				RequestImages(key, priority);
			}
			// 지구에서 넓은 타일은 2차식으로 둥근 모양을 나타낼 수 없어 거리와 상관없이 나눔
			bool isSplit = key.z < (std::min)(kImageMaxZoom, m_settings.maxZoom)
				&& (distance < patch.meters * splitRatio || (m_frame.m_isGlobe && key.z < 4));
			if (isSplit) for (int32_t i = 0; i < 4; i++) stack.push_back(key.GetChild(i));
			else nodes.push_back({ key, &patch, distance });
		}
		// 가까운 것부터 그려 가려진 픽셀 계산을 줄임
		std::sort(nodes.begin(), nodes.end(), [](const DrawNode& nodeA, const DrawNode& nodeB) { return nodeA.distance < nodeB.distance; });
	}

	// 이 타일이나 하위 타일에서 그릴 건물을 고른다. 그릴 것이 모두 준비됐거나 그릴 필요가 없으면 true
	bool WorldScene::CollectBuilding(const TileKey& key, const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting)
	{
		if (!m_settings.IsInArea(key)) return true;
		auto found = m_buildings.find(key.GetId());
		const BuildingData* data = found != m_buildings.end() ? found->second.data.get() : nullptr;
		const TilePatch& patch = GetPatch(key);
		float distance;
		if (!IsNodeVisible(key, patch, data && key.z == kBuildingMaxZoom ? data->minHeight : -50.0f,
			data && key.z == kBuildingMaxZoom ? data->maxHeight : 1500.0f, volume, distance,
			data ? (std::max)(data->tile.header.range * 2.0f, 1.0f) : 1.2f)) return true;
		const float range = static_cast<float>(m_settings.detail); // 그리는 거리에 곱하는 배율
		if (key.z == kBuildingMinZoom && distance > kBuildingRange[key.z - kBuildingMinZoom] * range) return true;

		// 가까우면 하위 타일 넷으로 나눔
		if (key.z < (std::min)(kBuildingMaxZoom, m_settings.maxZoom) && distance < kBuildingRange[key.z + 1 - kBuildingMinZoom] * range) {
			size_t previousCount = nodes.size();
			bool isComplete = true;
			for (int32_t i = 0; i < 4; i++) isComplete &= CollectBuilding(key.GetChild(i), volume, nodes, isRequesting);
			if (isComplete) return true;
			if (data) nodes.resize(previousCount); // 자식이 다 준비되기 전에는 넓은 타일로 대신함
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

	// 카메라 둘레에서 그릴 건물 타일을 고른다
	void WorldScene::SelectBuildings(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting)
	{
		nodes.clear();
		if (!m_settings.layers.IsKindShown(LayerKind::Building) || m_camera.m_height > kBuildingRange[0] * m_settings.detail + 2000.0) return;
		// 카메라 둘레의 가장 넓은 건물 타일부터 확인
		glm::dvec2 center = Geo::LonLatToTile({ m_camera.m_longitude, m_camera.m_latitude }, kBuildingMinZoom);
		double tileMeters = 2.0 * Geo::kPi * Geo::kSemiMajor * std::cos(m_camera.m_latitude * Geo::kDegToRad) / std::ldexp(1.0, kBuildingMinZoom);
		int32_t reach = static_cast<int32_t>(std::ceil(kBuildingRange[0] * m_settings.detail / tileMeters)); // 확인할 타일 수 (한쪽)
		for (int32_t y = -reach; y <= reach; y++) {
			for (int32_t x = -reach; x <= reach; x++) {
				TileKey key{ kBuildingMinZoom, static_cast<int32_t>(center.x) + x, static_cast<int32_t>(center.y) + y };
				glm::dvec2 tileCenter = Geo::TileToLonLat({ key.x + 0.5, key.y + 0.5 }, key.z);
				if (IsBuildingArea(tileCenter)) CollectBuilding(key, volume, nodes, isRequesting);
			}
		}
		std::sort(nodes.begin(), nodes.end(), [](const DrawNode& nodeA, const DrawNode& nodeB) { return nodeA.distance < nodeB.distance; });
	}
#pragma endregion

#pragma region 빛과 투영

	// 날짜와 시각으로 태양 방향과 하늘빛을 정한다
	void WorldScene::UpdateSun()
	{
		auto getSmoothStep = [](float start, float end, float value) { // start에서 0, end에서 1로 부드럽게 변함
			float ratio = std::clamp((value - start) / (end - start), 0.0f, 1.0f);
			return ratio * ratio * (3.0f - 2.0f * ratio);
		};
		const float space = m_frame.m_isGlobe ? getSmoothStep(100000.0f, 1500000.0f, static_cast<float>(m_camera.m_height)) : 0.0f; // 0 땅 ~ 1 우주
		glm::dvec3 localSun = GetSunDirection(m_camera.m_longitude, m_camera.m_latitude, m_settings.hour, m_settings.dayOfYear);
		if (!m_settings.isShowDayNight) // 늘 낮: 땅에서는 남서쪽 하늘의 해, 우주에서는 보이는 쪽이 고르게 밝도록 카메라 쪽의 해
			localSun = glm::normalize(glm::mix(glm::dvec3(-0.35, -0.45, 0.82), glm::dvec3(0.0, 0.0, 1.0), static_cast<double>(space)));
		glm::vec3 sun = glm::vec3(m_frame.GetAxes({ m_camera.m_longitude, m_camera.m_latitude, 0.0 }) * localSun);
		float altitude = static_cast<float>(localSun.z); // 지평선 0, 머리 위 1
		float day      = getSmoothStep(-0.12f, 0.12f, altitude); // 0 밤 ~ 1 낮
		float high     = getSmoothStep(0.0f, 0.45f, altitude);   // 0 노을 ~ 1 한낮
		float strength = getSmoothStep(-0.02f, 0.10f, altitude); // 햇빛 세기

		// 우주에서는 카메라 아래가 밤이어도 해가 비치는 쪽이 보여야 하므로, 밝기를 낮 기준으로 두고 셰이더가 지점마다 밤을 계산
		day      = glm::mix(day, 1.0f, space);
		high     = glm::mix(high, 1.0f, space);
		strength = glm::mix(strength, 1.0f, space);

		// 하늘빛과 안개
		m_uniforms.sunDirection = glm::vec4(sun, day);
		m_uniforms.sunColor     = glm::vec4(glm::mix(glm::vec3(1.0f, 0.55f, 0.28f), glm::vec3(0.86f, 0.82f, 0.74f), high) * strength, space);
		m_uniforms.skyLight     = glm::vec4(glm::mix(glm::vec3(0.17f, 0.21f, 0.33f),
			glm::mix(glm::vec3(0.36f, 0.37f, 0.45f), glm::vec3(0.38f, 0.43f, 0.51f), high), day), 0.0f);
		m_uniforms.groundLight  = glm::vec4(glm::mix(glm::vec3(0.05f, 0.06f, 0.09f), glm::vec3(0.40f, 0.39f, 0.37f), day), 0.0f);
		glm::vec3 fog    = glm::mix(glm::vec3(0.05f, 0.07f, 0.12f), glm::mix(glm::vec3(0.86f, 0.62f, 0.46f), glm::vec3(0.76f, 0.84f, 0.92f), high), day);
		glm::vec3 zenith = glm::mix(glm::vec3(0.01f, 0.02f, 0.05f), glm::mix(glm::vec3(0.25f, 0.33f, 0.52f), glm::vec3(0.25f, 0.47f, 0.80f), high), day);
		if (!m_settings.isShowSky) fog = zenith = m_settings.background * glm::mix(0.12f, 1.0f, day); // 밤에는 바탕도 어둡게
		// 지평선까지의 거리(m). 우주에서는 땅이 뿌옇게 덮이지 않게 늘림
		double horizon = 3570.0 * std::sqrt((std::max)(m_camera.m_height, 1.0)) * (1.0 + space * 8.0);
		m_uniforms.fogColor    = glm::vec4(fog, m_settings.isShowFog ? static_cast<float>(1.0 / (std::max)(35000.0, horizon * 1.5)) : 0.0f);
		if (!m_settings.isShowSky) m_uniforms.fogColor.w *= 1.0f - space; // 우주에서 지구를 덮는 푸른빛도 공기이므로 함께 끔
		m_uniforms.zenithColor = glm::vec4(zenith, static_cast<float>(m_camera.m_height));
		m_uniforms.up          = glm::vec4(glm::vec3(m_camera.m_worldUp), static_cast<float>(std::fmod(GetNow(), 3600.0)));
		m_uniforms.earthCenter = m_frame.m_isGlobe ? glm::vec4(glm::vec3(-m_camera.m_eye), static_cast<float>(Geo::kSemiMajor)) : glm::vec4(0.0f);
		m_uniforms.look = glm::vec4(m_settings.isShowWave, m_settings.isShowSky, m_settings.isShowDayNight, 0.0f);
	}

	// 보이는 타일까지의 거리에 맞춰 가까운 면과 먼 면을 정한다
	void WorldScene::UpdateProjection(int32_t width, int32_t height)
	{
		m_nearest  = 1e30f;
		m_farthest = 100.0f;
		for (const DrawNode& node : m_visibleTerrain) {
			m_nearest  = (std::min)(m_nearest, node.distance);
			m_farthest = (std::max)(m_farthest, node.distance + static_cast<float>(node.patch->meters) * 1.5f);
		}
		for (const DrawNode& node : m_visibleBuildings) m_nearest = (std::min)(m_nearest, node.distance);

		// 극지방: 카메라와 가장 가까운 지점이 보일 때만 그림
		for (Pole& pole : m_poles) {
			const double side = &pole == m_poles ? 1.0 : -1.0; // 북극 1, 남극 -1
			glm::dvec3 closest(m_camera.m_longitude, side * (std::max)(side * m_camera.m_latitude, 85.05), 3000.0);
			const bool isInArea = side > 0.0 ? m_settings.area.w > 85.05 : m_settings.area.y < -85.05;
			pole.isVisible = m_frame.m_isGlobe && pole.indexCount && isInArea && !IsBeyondHorizon(m_frame.ToWorld(closest));
			if (!pole.isVisible) continue;
			closest.z = 0.0;
			double distance = glm::length(m_frame.ToWorld(closest) - m_camera.m_eye);
			m_nearest  = (std::min)(m_nearest, static_cast<float>((std::max)(distance - 4000.0, 5.0)));
			m_farthest = (std::max)(m_farthest, static_cast<float>(distance + 1200000.0));
		}
		m_objects.Prepare(*this, m_camera, m_frame, m_nearest, m_farthest);
		if (m_nearest > 1e29f) m_nearest = 1.0f;
		// 가까운 면은 화면 모서리 방향으로도 잘리지 않게 줄임
		double tangent   = std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad);
		double diagonal  = std::sqrt(1.0 + tangent * tangent * (1.0 + m_camera.m_aspect * m_camera.m_aspect));
		double nearPlane = std::clamp(m_nearest * 0.8 / diagonal, 0.3, 1.0e6);
		double farPlane  = (std::max)(m_farthest * 1.05, nearPlane * 10.0);

		glm::mat4 projection(0.0f);
		projection[0][0] = static_cast<float>(1.0 / (tangent * m_camera.m_aspect));
		projection[1][1] = static_cast<float>(1.0 / tangent);
		projection[2][3] = -1.0f;
		if (m_isReversedZ) { // 가까운 면 1, 먼 면 0
			projection[2][2] = static_cast<float>(nearPlane / (farPlane - nearPlane));
			projection[3][2] = static_cast<float>(farPlane * nearPlane / (farPlane - nearPlane));
		}
		else {
			projection[2][2] = static_cast<float>(-(farPlane + nearPlane) / (farPlane - nearPlane));
			projection[3][2] = static_cast<float>(-2.0 * farPlane * nearPlane / (farPlane - nearPlane));
		}
		glm::vec3 right(m_camera.m_right), up(m_camera.m_up), forward(m_camera.m_forward);
		glm::mat4 view(glm::vec4(right.x, up.x, -forward.x, 0.0f), glm::vec4(right.y, up.y, -forward.y, 0.0f),
			glm::vec4(right.z, up.z, -forward.z, 0.0f), glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)); // 카메라가 원점이므로 회전만
		m_uniforms.viewProjection = projection * view;
		m_uniforms.inverseViewProjection = glm::inverse(m_uniforms.viewProjection);
	}

	// 가까운 곳, 중간, 먼 곳을 나눠 그림자 맵 3장을 배치 (CSM)
	void WorldScene::UpdateCascades(double viewDistance)
	{
		const float start = (std::max)(m_nearest * 0.9f, 5.0f);
		const float end   = static_cast<float>(viewDistance);
		const double tangent       = std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad);
		const double cornerSquared = tangent * tangent * (1.0 + m_camera.m_aspect * m_camera.m_aspect); // 화면 모서리 방향 tan의 제곱
		const glm::vec3 sun(m_uniforms.sunDirection);
		glm::dmat3 axes = m_frame.GetAxes({ m_camera.m_longitude, m_camera.m_latitude, 0.0 });
		glm::vec3 right = glm::normalize(glm::cross(glm::vec3(axes[1]), sun)); // 그림자 맵의 가로
		glm::vec3 up    = glm::cross(sun, right);                              // 그림자 맵의 세로

		m_cascadeCount = end / start < 2.5f ? 1 : kCascadeCount; // 위에서 내려다볼 때처럼 거리 차이가 작으면 한 장이면 충분
		m_uniforms.cascadeFar = glm::vec4(end);
		float previous = start;
		// 땅에 서서 볼 때는 첫 장을 더 가까이 모아 사람 크기의 그림자도 또렷하게
		const float nearShare = glm::mix(0.97f, 0.8f, glm::smoothstep(20.0f, 200.0f, start));
		for (int32_t i = 0; i < m_cascadeCount; i++) {
			float ratio = static_cast<float>(i + 1) / m_cascadeCount;
			float split = glm::mix(start + (end - start) * ratio, start * std::pow(end / start, ratio), nearShare);
			// 이 거리 구간을 감싸는 구. 카메라를 돌려도 크기가 변하지 않아 그림자가 떨리지 않음
			double nearDistance   = previous / std::sqrt(1.0 + cornerSquared);
			double farDistance    = split;
			double centerDistance = (std::min)((nearDistance + farDistance) * 0.5 * (1.0 + cornerSquared), farDistance);
			double radius = std::sqrt((std::max)((farDistance - centerDistance) * (farDistance - centerDistance) + cornerSquared * farDistance * farDistance,
				(nearDistance - centerDistance) * (nearDistance - centerDistance) + cornerSquared * nearDistance * nearDistance));
			glm::dvec3 center = m_camera.m_forward * centerDistance;
			double texelSize = 2.0 * radius / kShadowSize; // 그림자 맵 한 칸의 크기(m)
			auto snapToTexel = [&](const glm::vec3& axis) { // 카메라가 움직여도 칸의 경계가 땅에 고정되게 맞춤
				double eye = glm::dot(m_camera.m_eye, glm::dvec3(axis));
				return std::floor((eye + glm::dot(center, glm::dvec3(axis))) / texelSize) * texelSize - eye;
			};
			float centerX  = static_cast<float>(snapToTexel(right));
			float centerY  = static_cast<float>(snapToTexel(up));
			float centerZ  = static_cast<float>(glm::dot(center, glm::dvec3(sun)));
			float halfSize = static_cast<float>(radius);
			float top      = centerZ + halfSize + kCasterDistance; // 해 쪽 끝
			float bottom   = centerZ - halfSize;

			// 카메라 기준 위치 -> xy -1~1, z 0~1
			glm::mat4 toBox(glm::vec4(right.x / halfSize, up.x / halfSize, -sun.x / (top - bottom), 0.0f),
				glm::vec4(right.y / halfSize, up.y / halfSize, -sun.y / (top - bottom), 0.0f),
				glm::vec4(right.z / halfSize, up.z / halfSize, -sun.z / (top - bottom), 0.0f),
				glm::vec4(-centerX / halfSize, -centerY / halfSize, top / (top - bottom), 1.0f));
			Cascade& cascade = m_cascades[i];
			cascade.render = glm::mat4(glm::vec4(1, 0, 0, 0), glm::vec4(0, 1, 0, 0), glm::vec4(0, 0, 2, 0), glm::vec4(0, 0, -1, 1)) * toBox;
			m_uniforms.cascade[i] = glm::mat4(glm::vec4(0.5f, 0, 0, 0), glm::vec4(0, 0.5f, 0, 0), glm::vec4(0, 0, 1, 0), glm::vec4(0.5f, 0.5f, 0, 1)) * toBox;
			m_uniforms.cascadeFar[i]   = split;
			m_uniforms.cascadeTexel[i] = static_cast<float>(texelSize);
			cascade.volume.count = 6;
			cascade.volume.planes[0] = glm::vec4(right, halfSize - centerX);
			cascade.volume.planes[1] = glm::vec4(-right, halfSize + centerX);
			cascade.volume.planes[2] = glm::vec4(up, halfSize - centerY);
			cascade.volume.planes[3] = glm::vec4(-up, halfSize + centerY);
			cascade.volume.planes[4] = glm::vec4(sun, -bottom);
			cascade.volume.planes[5] = glm::vec4(-sun, top);
			previous = split;
		}
		m_uniforms.cascadeFar.w = 1.0f / kShadowSize;
	}
#pragma endregion

#pragma region 그리기

	// 타일의 위치와 굽은 모양을 셰이더에 넣음
	void WorldScene::SetPatch(Program& program, const TilePatch& patch)
	{
		program.Set("u_origin", glm::vec3(patch.origin - m_camera.m_eye));
		program.Set("u_points", patch.points.data(), 9);
		program.Set("u_ups", patch.ups.data(), 9);
	}

	// 고른 지형 타일을 그린다. 그림자 맵에는 모양만 필요하므로 그림을 연결하지 않음
	void WorldScene::DrawTerrain(Program& program, const std::vector<DrawNode>& nodes, bool isShadow)
	{
		program.Use();
		if (!isShadow) {
			program.Set("u_heights", 0);
			program.Set("u_normals", 1);
			program.Set("u_shadowMap", 3);
		}
		for (const DrawNode& node : nodes) {
			SetPatch(program, *node.patch);
			TileKey foundKey;
			const TerrainEntry* terrain = FindTerrain(node.key, foundKey);
			glm::vec4 heightRect(0.0f, 0.0f, 1.0f, 1.0f); // 상위 타일에서 이 타일이 차지하는 부분 (왼쪽, 위, 너비, 높이)
			int32_t zoomDifference = 0;
			if (terrain) {
				zoomDifference = node.key.z - foundKey.z;
				float size = std::ldexp(1.0f, -zoomDifference);
				heightRect = glm::vec4((node.key.x - (foundKey.x << zoomDifference)) * size, (node.key.y - (foundKey.y << zoomDifference)) * size, size, size);
			}
			glActiveTexture(GL_TEXTURE0);
			glBindTexture(GL_TEXTURE_2D, terrain ? terrain->heights : m_seaHeights);
			program.Set("u_heightRect", heightRect);
			program.Set("u_heightStep", terrain ? terrain->data->tile.step : kHeightStep);
			program.Set("u_skirt", static_cast<float>((std::min)(node.patch->meters * 0.03, 3000.0)));
			if (!isShadow) {
				glActiveTexture(GL_TEXTURE1);
				glBindTexture(GL_TEXTURE_2D, terrain ? terrain->normals : m_seaNormals);
				// 이 타일의 그림이 아직 없으면 받아 둔 상위 타일의 해당 부분을 사용
				ImagePart parts[kMaxImages];
				SetImages(program, parts, FindImages(node.key, parts));
				// 물결 무늬는 줌 15 타일 하나에 꼭 맞게 되풀이되므로 줌이 달라도 이어짐
				const int32_t deeper = (std::max)(node.key.z - 15, 0);
				const int32_t mask   = (1 << deeper) - 1;
				program.Set("u_waveRect", glm::vec4(static_cast<float>(node.key.x & mask) / (mask + 1), static_cast<float>(node.key.y & mask) / (mask + 1),
					node.key.z >= 10 ? std::ldexp(1.0f, 15 - node.key.z) : 0.0f, 0.0f));
			}
			// 바다는 평면이면 한 칸으로 충분하고, 지구는 굽은 모양을 위해 칸이 필요
			const Grid& grid = m_grids[terrain ? (std::max)(6 - zoomDifference, 0) : m_frame.m_isGlobe && node.key.z < 10 ? 5 : 1];
			glBindVertexArray(grid.vao);
			glDrawElements(GL_TRIANGLES, grid.indexCount, GL_UNSIGNED_SHORT, nullptr);
			PerfStats::Get().AddDraw(GL_TRIANGLES, grid.indexCount);
		}
	}

	// 켜 둔 지도 그림을 위에 놓인 것부터 모음. 지구를 높은 곳에서 볼 때는 화면 전체를 전 세계 그림만으로 그림
	void WorldScene::UpdateShownImages()
	{
		m_shownImages.clear();
		const std::vector<MapLayer>& layers = m_settings.layers.GetAll();
		bool hasWorldwide = false;
		for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
			const ImageSource* source = layer->kind == LayerKind::Image && layer->isShown && layer->opacity > 0.0f ? GetImageSource(layer->source) : nullptr;
			if (!source || (source->IsFile() && m_worldFile.empty())) continue;
			hasWorldwide |= source->IsWorldwide() && !source->isTransparent && layer->opacity >= 1.0f; // 바탕이 될 수 있는 그림만
			m_shownImages.push_back({ layer->source, source, layer->opacity });
		}
		if (hasWorldwide && m_frame.m_isGlobe && m_camera.m_height > 500000.0)
			std::erase_if(m_shownImages, [](const ShownImage& shown) { return !shown.source->IsWorldwide(); });
	}

	// 없는 그림을 요청. 받지 못했던 그림은 60초 뒤에 다시 요청
	void WorldScene::RequestImages(const TileKey& node, float priority)
	{
		const double now = GetNow();
		bool isCovered = false; // 위에 놓인 불투명한 그림에 가리는지
		for (const ShownImage& shown : m_shownImages) {
			TileKey key = node;
			key.layer = shown.number;
			if (!shown.source->HasTile(key) || (isCovered && !shown.source->IsFile())) continue; // 가려서 안 보이는 그림은 인터넷에서 받지 않음
			auto entry = m_images.find(key.GetId());
			const bool isMissing = entry != m_images.end() && !entry->second.texture; // 서버에 없거나 받지 못한 그림
			isCovered |= !shown.source->isTransparent && shown.opacity >= 1.0f && !isMissing;
			if (entry == m_images.end()) { m_imageRequests.push_back({ key, priority }); continue; }
			entry->second.used = m_frameNumber;
			if (entry->second.failedAt < 0.0) continue;
			if (now - entry->second.failedAt > 60.0) { m_images.erase(entry); m_imageRequests.push_back({ key, priority + 10.0f }); }
			else if (m_retryAt < 0.0 || entry->second.failedAt + 61.0 < m_retryAt) m_retryAt = entry->second.failedAt + 61.0;
		}
	}

	// 자신이나 상위 타일 중 받아 둔 그림을 찾는다. 없으면 texture가 0
	WorldScene::ImagePart WorldScene::FindImage(const TileKey& node, const ShownImage& shown)
	{
		TileKey key = node;
		for (key.layer = shown.number; key.z >= 0; key = key.GetParent()) {
			auto image = m_images.find(key.GetId());
			if (image == m_images.end() || !image->second.texture) continue;
			image->second.used = m_frameNumber;
			int32_t zoomDifference = node.z - key.z;
			float size = std::ldexp(1.0f, -zoomDifference);
			const glm::vec4 rect((node.x - (key.x << zoomDifference)) * size, (node.y - (key.y << zoomDifference)) * size, size, size);
			return { image->second.texture, rect, shown.opacity, key.z };
		}
		return { 0, glm::vec4(0.0f), 0.0f, -1 };
	}

	// 범위 밖이거나 서버가 없다고 답한 그림. 아직 받는 중이거나 받지 못한 것은 false
	bool WorldScene::HasNoImage(const TileKey& node, const ShownImage& shown, int32_t zoom) const
	{
		TileKey key = node;
		while (key.z > zoom) key = key.GetParent();
		key.layer = shown.number;
		if (!shown.source->HasTile(key)) return true;
		auto image = m_images.find(key.GetId());
		return image != m_images.end() && !image->second.texture && image->second.failedAt < 0.0;
	}

	// 위에서부터 모으다가 아래를 다 가리는 그림을 만나면 멈춤. 자리가 모자라면 마지막 자리에는 가리는 그림을 넣음. 모은 수를 돌려줌
	int32_t WorldScene::FindImages(const TileKey& node, ImagePart (&parts)[kMaxImages])
	{
		int32_t count = 0;
		for (size_t i = 0; i < m_shownImages.size(); i++) {
			const ShownImage& shown = m_shownImages[i];
			const ImagePart   part  = FindImage(node, shown);
			if (!part.texture) continue;
			if (!shown.source->isTransparent && part.zoom < node.z) {
				// 상위 그림을 늘려 쓰는 곳인데 아래 레이어에 더 자세한 그림이 있고 이 레이어에는 원래 없으면 아래 것을 보임
				bool isWorse = false;
				for (size_t j = i + 1; j < m_shownImages.size() && !isWorse; j++) {
					const ImagePart lower = FindImage(node, m_shownImages[j]);
					isWorse = !m_shownImages[j].source->isTransparent && lower.texture && lower.zoom > part.zoom && HasNoImage(node, shown, lower.zoom);
				}
				if (isWorse) continue;
			}
			const bool isCovering = !shown.source->isTransparent && shown.opacity >= 1.0f;
			if (count < kMaxImages) parts[count++] = part;
			else if (isCovering) parts[kMaxImages - 1] = part;
			if (isCovering) break;
		}
		return count;
	}

	// parts는 위에 놓인 것부터, 셰이더에는 아래에 깔리는 것부터 넣음. 텍스처 단위 2, 5, 6, 7을 씀 (3 그림자 맵, 4 건물 색)
	void WorldScene::SetImages(Program& program, const ImagePart* parts, int32_t count)
	{
		constexpr int32_t units[kMaxImages] = { 2, 5, 6, 7 };
		const char* names[kMaxImages] = { "u_image0", "u_image1", "u_image2", "u_image3" };
		glm::vec4 rects[kMaxImages] = {};
		glm::vec4 opacities(0.0f);
		for (int32_t i = 0; i < kMaxImages; i++) {
			program.Set(names[i], units[i]); // 안 쓰는 것도 자료형이 다른 그림과 같은 단위를 가리키지 않게 함
			if (i >= count) continue;
			const ImagePart& part = parts[count - 1 - i];
			glActiveTexture(GL_TEXTURE0 + units[i]);
			glBindTexture(GL_TEXTURE_2D, part.texture);
			rects[i]     = part.rect;
			opacities[i] = part.opacity;
		}
		program.Set("u_imageRects", rects, kMaxImages);
		program.Set("u_opacities", opacities);
		program.Set("u_imageCount", count);
	}

	// 받지 못한 그림을 다시 받을 때가 됐는지
	bool WorldScene::IsRetryTime() const { return m_retryAt >= 0.0 && GetNow() > m_retryAt; }

	// 극지방: 극점을 중심으로 한 고리 17개. 바깥 고리 하나는 타일과의 틈을 가리려고 아래로 내림
	void WorldScene::CreatePoles()
	{
		constexpr int32_t columns = 256, rows = 16; // Tools/world/make_world_tiles.py와 같은 값
		for (int32_t index = 0; index < 2 && !m_worldFile.empty(); index++) {
			// 높이 읽기
			std::vector<uint8_t> packed, raw, imageBytes;
			if (!ReadBlob(m_worldFile, TileLayer::PolarHeight, { 0, index, 0 }, packed) || !Decompress(packed.data(), packed.size(), raw)
				|| raw.size() != (columns + 1) * (rows + 1) * sizeof(float)) continue;
			Pole& pole = m_poles[index];
			pole.heights.resize((columns + 1) * (rows + 1));
			memcpy(pole.heights.data(), raw.data(), raw.size());
			if (m_isFlat) for (float& height : pole.heights) height = FlattenHeight(height);
			const double sign = index == 0 ? 1.0 : -1.0;              // 북극 1, 남극 -1
			const double edge = Geo::TileToLonLat({ 0.0, 0.0 }, 0).y; // 타일이 끝나는 위도
			WorldFrame globe;
			globe.m_isGlobe = true;
			pole.center = globe.ToWorld({ 0.0, sign * 90.0, 0.0 });

			// 정점 (row -1은 아래로 내린 바깥 고리)
			struct Vertex
			{
				glm::vec3 position; // 극점 기준 위치
				float     height;   // 높이(m)
				glm::vec3 up;       // 위쪽 방향
				glm::vec2 image;    // 그림 위치 (0~1)
			};
			std::vector<Vertex> vertices;
			std::vector<uint16_t> indices;
			for (int32_t row = -1; row <= rows; row++) {
				for (int32_t column = 0; column <= columns; column++) {
					const double latitude  = edge + (90.0 - edge) * (std::max)(row, 0) / rows;
					const double longitude = -180.0 + 360.0 * column / columns;
					const double angle     = longitude * Geo::kDegToRad;
					const double radius    = (90.0 - latitude) / (90.0 - 84.8); // 극점 0, 그림 가장자리(위도 84.8도) 1
					const float height = pole.heights[static_cast<size_t>((std::max)(row, 0)) * (columns + 1) + column];
					Vertex vertex;
					vertex.position = glm::vec3(globe.ToWorld({ longitude, sign * latitude, height - (row < 0 ? 20000.0 : 0.0) }) - pole.center);
					vertex.height   = height;
					vertex.up       = glm::vec3(globe.GetUp({ longitude, sign * latitude, 0.0 }));
					vertex.image    = glm::vec2(std::cos(angle) * radius, std::sin(angle) * radius) * 0.5f + 0.5f;
					vertices.push_back(vertex);
				}
			}

			// 삼각형. 남극은 위도 방향이 반대라 도는 순서를 뒤집음
			for (int32_t row = 0; row <= rows; row++) {
				for (int32_t column = 0; column < columns; column++) {
					uint16_t outer     = static_cast<uint16_t>(row * (columns + 1) + column);
					uint16_t outerNext = outer + 1;
					uint16_t inner     = static_cast<uint16_t>(outer + columns + 1);
					uint16_t innerNext = inner + 1;
					if (index == 0) for (uint16_t vertexIndex : { outer, outerNext, innerNext, outer, innerNext, inner }) indices.push_back(vertexIndex);
					else            for (uint16_t vertexIndex : { outer, innerNext, outerNext, outer, inner, innerNext }) indices.push_back(vertexIndex);
				}
			}

			// GPU로 올리기
			pole.indexCount = static_cast<int32_t>(indices.size());
			glGenVertexArrays(1, &pole.vao);
			glBindVertexArray(pole.vao);
			glGenBuffers(2, pole.buffers);
			glBindBuffer(GL_ARRAY_BUFFER, pole.buffers[0]);
			glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(Vertex), vertices.data(), GL_STATIC_DRAW);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, pole.buffers[1]);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * 2, indices.data(), GL_STATIC_DRAW);
			const GLint sizes[] = { 3, 1, 3, 2 }; // Vertex 멤버마다 float 수
			size_t offset = 0;
			for (GLuint i = 0; i < 4; i++) {
				glEnableVertexAttribArray(i);
				glVertexAttribPointer(i, sizes[i], GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offset));
				offset += sizes[i] * sizeof(float);
			}
			glBindVertexArray(0);

			// 그림
			std::unique_ptr<ImageData> picture = ReadBlob(m_worldFile, TileLayer::PolarImage, { 0, index, 0 }, imageBytes) ? DecodeImage(imageBytes) : nullptr;
			if (!picture) continue;
			glGenTextures(1, &pole.texture);
			glBindTexture(GL_TEXTURE_2D, pole.texture);
			glTexStorage2D(GL_TEXTURE_2D, 8, GL_RGBA8, picture->width, picture->height);
			glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, picture->width, picture->height, GL_RGBA, GL_UNSIGNED_BYTE, picture->pixels.data());
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
		}
	}

	void WorldScene::ReleasePoles()
	{
		for (Pole& pole : m_poles) {
			glDeleteVertexArrays(1, &pole.vao);
			glDeleteBuffers(2, pole.buffers);
			glDeleteTextures(1, &pole.texture);
			pole = Pole();
		}
	}

	// 극지방의 높이. 가장 가까운 격자점의 값
	float WorldScene::GetPoleHeight(double longitude, double latitude) const
	{
		const Pole& pole = m_poles[latitude > 0.0 ? 0 : 1];
		const double edge = Geo::TileToLonLat({ 0.0, 0.0 }, 0).y;
		if (pole.heights.empty()) return 0.0f;
		int32_t row    = std::clamp(static_cast<int32_t>(std::lround((std::abs(latitude) - edge) / (90.0 - edge) * 16.0)), 0, 16);
		int32_t column = std::clamp(static_cast<int32_t>(std::lround((std::remainder(longitude, 360.0) + 180.0) / 360.0 * 256.0)), 0, 256);
		return pole.heights[static_cast<size_t>(row) * 257 + column];
	}

	// 보이는 극지방을 그린다
	void WorldScene::DrawPoles()
	{
		ImagePart part{ 0, glm::vec4(0.0f), 0.0f, 0 }; // 전 세계 사진 레이어의 투명도를 따름
		for (const ShownImage& shown : m_shownImages) if (shown.source->IsFile()) part.opacity = shown.opacity;
		for (Pole& pole : m_poles) {
			if (!pole.isVisible) continue;
			m_poleProgram.Use();
			m_poleProgram.Set("u_origin", glm::vec3(pole.center - m_camera.m_eye));
			m_poleProgram.Set("u_normals", 1);
			m_poleProgram.Set("u_shadowMap", 3);
			part.texture = pole.texture;
			SetImages(m_poleProgram, &part, pole.texture && part.opacity > 0.0f ? 1 : 0);
			glActiveTexture(GL_TEXTURE1);
			glBindTexture(GL_TEXTURE_2D, m_seaNormals);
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
		constexpr size_t width = 256; // 색 그림의 너비. building.vert와 같은 값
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
		glDeleteTextures(1, &entry.styles);
		entry.styles = 0;
		if (colors.empty()) return;
		glGenTextures(1, &entry.styles);
		glBindTexture(GL_TEXTURE_2D, entry.styles);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
		glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, static_cast<GLsizei>(colors.size() / width));
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, static_cast<GLsizei>(colors.size() / width), GL_RGBA, GL_UNSIGNED_BYTE, colors.data());
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}

	// 고른 건물 타일을 그린다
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

	// 고른 건물을 덮는 반투명 면과 모서리 선을 그린다
	void WorldScene::DrawSelection()
	{
		if (!m_selectTriangles || !m_settings.layers.IsKindShown(LayerKind::Building)) return;
		// 범례로 숨긴 건물이면 상자도 숨김. 그 타일이 지금 화면에 없어도 알 수 있게 이 건물의 속성만 따로 읽어 둠
		if (m_styles.NeedFacts() && m_factsReader && m_selectedFacts.empty()) m_selectedFacts = m_factsReader({ m_selected.building });
		if (m_styles.GetStyle(m_selected.building, m_selectedFacts.empty() ? nullptr : m_selectedFacts.data()).a == BuildingStyles::kHidden) return;
		m_selectProgram.Use();
		SetPatch(m_selectProgram, GetPatch(m_selected.tile));
		m_selectProgram.Set("u_range", 1.0f);
		glBindVertexArray(m_selectVao);
		glEnable(GL_BLEND);
		glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glDisable(GL_CULL_FACE);
		m_selectProgram.Set("u_color", glm::vec4(1.0f, 0.55f, 0.10f, 0.45f));
		glDrawArrays(GL_TRIANGLES, 0, m_selectTriangles);
		m_selectProgram.Set("u_color", glm::vec4(1.0f, 0.35f, 0.0f, 1.0f));
		glDrawArrays(GL_LINES, m_selectTriangles, m_selectLines);
		glDisable(GL_BLEND);
	}

	// 창 크기나 MSAA가 바뀌면 화면 버퍼들을 다시 만든다
	void WorldScene::ResizeTargets(int32_t width, int32_t height)
	{
		if (width == m_targetWidth && height == m_targetHeight && m_settings.samples == m_targetSamples) return;
		m_targetWidth   = width;
		m_targetHeight  = height;
		m_targetSamples = m_settings.samples;
		if (!m_sceneTarget) {
			glGenFramebuffers(1, &m_sceneTarget);
			glGenFramebuffers(1, &m_resolveTarget);
			glGenFramebuffers(1, &m_depthTarget);
			glGenFramebuffers(1, &m_ambientTarget);
		}
		glDeleteRenderbuffers(1, &m_sceneColor);
		glDeleteRenderbuffers(1, &m_sceneDepth);
		glDeleteTextures(1, &m_resolveColor);
		glDeleteTextures(1, &m_depthMap);
		glDeleteTextures(1, &m_ambientMap);

		// 장면을 그리는 MSAA 버퍼
		GLint maxSamples = 1;
		glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
		int32_t samples = m_settings.samples > 1 ? (std::min)(m_settings.samples, maxSamples) : 0;
		glGenRenderbuffers(1, &m_sceneColor);
		glBindRenderbuffer(GL_RENDERBUFFER, m_sceneColor);
		glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, width, height);
		glGenRenderbuffers(1, &m_sceneDepth);
		glBindRenderbuffer(GL_RENDERBUFFER, m_sceneDepth);
		glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT32F, width, height);
		glBindFramebuffer(GL_FRAMEBUFFER, m_sceneTarget);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_sceneColor);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_sceneDepth);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) Log("화면 버퍼를 만들지 못함");

		// MSAA를 풀어 담는 그림
		glGenTextures(1, &m_resolveColor);
		glBindTexture(GL_TEXTURE_2D, m_resolveColor);
		glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
		glBindFramebuffer(GL_FRAMEBUFFER, m_resolveTarget);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_resolveColor, 0);

		// 구석 음영: 깊이는 화면과 같은 크기, 음영은 가로세로 절반
		auto createTexture = [](GLuint& texture, GLenum format, int32_t textureWidth, int32_t textureHeight) {
			glGenTextures(1, &texture);
			glBindTexture(GL_TEXTURE_2D, texture);
			glTexStorage2D(GL_TEXTURE_2D, 1, format, textureWidth, textureHeight);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		};
		createTexture(m_depthMap, GL_DEPTH_COMPONENT32F, width, height);
		glBindFramebuffer(GL_FRAMEBUFFER, m_depthTarget);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_depthMap, 0);
		createTexture(m_ambientMap, GL_R8, (width + 1) / 2, (height + 1) / 2);
		glBindFramebuffer(GL_FRAMEBUFFER, m_ambientTarget);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_ambientMap, 0);
	}

	// 건물 사이나 벽 아래처럼 하늘이 덜 보이는 곳을 어둡게 함
	void WorldScene::DrawAmbient(int32_t width, int32_t height)
	{
		const float radius = 14.0f;   // 어둡게 하는 둘레 (m)
		const float range  = 3500.0f; // 이보다 먼 곳은 계산하지 않음 (m)
		if (!m_settings.isShowAmbient || m_nearest > range) return;
		// MSAA 깊이를 셰이더가 읽을 수 있는 그림으로 복사
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_sceneTarget);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_depthTarget);
		glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_DEPTH_BUFFER_BIT, GL_NEAREST);

		// 음영 계산
		const glm::vec4 view(width, height, m_pixelsPerRadian, m_isReversedZ ? 1.0f : 0.0f);
		glDisable(GL_DEPTH_TEST);
		glBindVertexArray(m_emptyVao);
		glBindFramebuffer(GL_FRAMEBUFFER, m_ambientTarget);
		glViewport(0, 0, (width + 1) / 2, (height + 1) / 2);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, m_depthMap);
		m_ambientProgram.Use();
		m_ambientProgram.Set("u_depth", 0);
		m_ambientProgram.Set("u_view", view);
		m_ambientProgram.Set("u_radius", radius);
		m_ambientProgram.Set("u_range", range);
		glDrawArrays(GL_TRIANGLES, 0, 3);

		// 화면에 입히기
		glBindFramebuffer(GL_FRAMEBUFFER, m_sceneTarget);
		glViewport(0, 0, width, height);
		glActiveTexture(GL_TEXTURE1);
		glBindTexture(GL_TEXTURE_2D, m_ambientMap);
		m_ambientApply.Use();
		m_ambientApply.Set("u_depth", 0);
		m_ambientApply.Set("u_occlusion", 1);
		m_ambientApply.Set("u_view", view);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ZERO, GL_SRC_COLOR); // 그려진 색에 곱함
		glDrawArrays(GL_TRIANGLES, 0, 3);
		glDisable(GL_BLEND);
		glEnable(GL_DEPTH_TEST);
	}

	// 한 프레임을 그린다: 타일 고르기 -> 그림자 맵 -> 장면 -> 창으로 복사
	void WorldScene::Render(int32_t x, int32_t y, int32_t width, int32_t height)
	{
		if (!m_isReady || width <= 0 || height <= 0) return;
		m_frameNumber++;
		m_needRedraw = false;
		ReceiveTiles();

		m_camera.m_aspect = static_cast<double>(width) / height;
		float ground = GetGroundHeight(m_camera.m_longitude, m_camera.m_latitude);
		m_camera.m_height = (std::max)(m_camera.m_height, ground + m_settings.minClearance); // 땅속으로 들어가지 않게
		m_camera.Update(m_frame);
		m_drawnCamera = m_camera;
		m_pixelsPerRadian = height / (2.0 * std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad));

		// 화면 네 변을 지나는 평면
		double tangent = std::tan(m_camera.m_fovY * 0.5 * Geo::kDegToRad); // 세로 절반
		double side    = tangent * m_camera.m_aspect;                      // 가로 절반
		m_viewVolume.count = 5;
		m_viewVolume.planes[0] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * side + m_camera.m_right)), 0.0f);
		m_viewVolume.planes[1] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * side - m_camera.m_right)), 0.0f);
		m_viewVolume.planes[2] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * tangent + m_camera.m_up)), 0.0f);
		m_viewVolume.planes[3] = glm::vec4(glm::normalize(glm::vec3(m_camera.m_forward * tangent - m_camera.m_up)), 0.0f);
		m_viewVolume.planes[4] = glm::vec4(glm::vec3(m_camera.m_forward), 0.0f);

		// 보이는 타일을 고르고 없는 타일 요청
		m_terrainRequests.clear();
		m_buildingRequests.clear();
		m_imageRequests.clear();
		m_factsRequests.clear();
		m_drawnStyles = m_styles.GetRevision();
		UpdateShownImages();
		SelectTerrain(m_viewVolume, m_visibleTerrain, true);
		SelectBuildings(m_viewVolume, m_visibleBuildings, true);
		m_terrainQueue.SetRequests(m_terrainRequests);
		m_imageQueue.SetRequests(m_imageRequests);

		UpdateSun();
		UpdateProjection(width, height);
		// 그림자는 해가 떠 있고 땅이 가까이 있을 때만
		const bool isShadow = m_settings.isShowShadow && m_uniforms.sunColor.x > 0.01f && m_nearest < 12000.0f;
		if (isShadow) {
			// 화면 네 모서리가 모두 땅에 닿으면 가장 먼 모서리까지만 그림자를 만듦
			double range  = std::clamp(m_nearest * 4.0, 3000.0, 30000.0);
			double corner = 0.0; // 가장 먼 모서리까지의 거리
			for (int32_t i = 0; i < 4; i++) {
				glm::dvec3 hit;
				if (!WorldCamera::HitSurface(m_frame, m_camera.m_eye, m_camera.GetRay(i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : -1.0), 0.0, hit)) {
					corner = 1.0e9;
					break;
				}
				corner = (std::max)(corner, glm::length(hit - m_camera.m_eye));
			}
			UpdateCascades((std::min)(range, corner * 1.02));
		}
		m_uniforms.cascadeTexel.w = isShadow ? 1.0f : 0.0f;
		glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_uniformBuffer);
		glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(m_uniforms), &m_uniforms);

		glDisable(GL_SCISSOR_TEST);
		glDisable(GL_BLEND);
		glEnable(GL_DEPTH_TEST);
		glDepthMask(GL_TRUE);
		glEnable(GL_CULL_FACE);
		glCullFace(GL_BACK);
		glFrontFace(GL_CCW);

		// 그림자 맵
		if (isShadow) {
			glBindFramebuffer(GL_FRAMEBUFFER, m_shadowTarget);
			glViewport(0, 0, kShadowSize, kShadowSize);
			glDepthFunc(GL_LESS);
			glClearDepthf(1.0f);
			glEnable(GL_POLYGON_OFFSET_FILL);
			glPolygonOffset(2.0f, 2.0f);
			for (int32_t i = 0; i < m_cascadeCount; i++) {
				glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, m_shadowMap, 0, i);
				glClear(GL_DEPTH_BUFFER_BIT);
				SelectTerrain(m_cascades[i].volume, m_shadowTerrain[i], false);
				SelectBuildings(m_cascades[i].volume, m_shadowBuildings[i], true); // 화면 밖에서 그림자만 드리우는 건물도 읽음
				m_terrainShadow.Use();
				m_terrainShadow.Set("u_shadowMatrix", m_cascades[i].render);
				m_terrainShadow.Set("u_heights", 0);
				DrawTerrain(m_terrainShadow, m_shadowTerrain[i], true);
				m_buildingShadow.Use();
				m_buildingShadow.Set("u_shadowMatrix", m_cascades[i].render);
				DrawBuildings(m_buildingShadow, m_shadowBuildings[i], true);
				m_objects.DrawShapes(&m_cascades[i].render);
			}
			glDisable(GL_POLYGON_OFFSET_FILL);
		}
		// 건물과 색칠할 속성은 화면 밖에서 그림자만 드리우는 것도 필요하므로 그림자까지 고른 뒤에 요청. 여러 번 고른 타일은 한 번만
		auto removeRepeated = [](auto& requests) {
			std::sort(requests.begin(), requests.end(), [](const auto& requestA, const auto& requestB) {
				return requestA.key.GetId() != requestB.key.GetId() ? requestA.key.GetId() < requestB.key.GetId() : requestA.priority < requestB.priority;
			});
			requests.erase(std::unique(requests.begin(), requests.end(), [](const auto& requestA, const auto& requestB) {
				return requestA.key.GetId() == requestB.key.GetId();
			}), requests.end());
		};
		removeRepeated(m_buildingRequests);
		removeRepeated(m_factsRequests);
		m_buildingQueue.SetRequests(m_buildingRequests);
		m_factsQueue.SetRequests(m_factsRequests);
		m_isIdle = m_terrainRequests.empty() && m_buildingRequests.empty() && m_imageRequests.empty() && m_factsRequests.empty();

		// 장면
		ResizeTargets(width, height);
		glDisable(GL_POLYGON_OFFSET_FILL);
		glBindFramebuffer(GL_FRAMEBUFFER, m_sceneTarget);
		glViewport(0, 0, width, height);
		if (m_isReversedZ) s_clipControl(kLowerLeft, kZeroToOne);
		glClearDepthf(m_isReversedZ ? 0.0f : 1.0f);
		glDepthFunc(m_isReversedZ ? GL_GREATER : GL_LESS);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
		glActiveTexture(GL_TEXTURE3);
		glBindTexture(GL_TEXTURE_2D_ARRAY, m_shadowMap);
		m_objects.DrawShapes(nullptr);
		DrawBuildings(m_buildingProgram, m_visibleBuildings, false);
		DrawTerrain(m_terrainProgram, m_visibleTerrain, false);
		DrawPoles();

		// 하늘은 아무것도 그려지지 않은 픽셀에만
		glDepthFunc(m_isReversedZ ? GL_GEQUAL : GL_LEQUAL);
		glDepthMask(GL_FALSE);
		m_skyProgram.Use();
		m_skyProgram.Set("u_farDepth", m_isReversedZ ? 0.0f : 1.0f);
		m_skyProgram.Set("u_shadowMap", 3);
		glBindVertexArray(m_emptyVao);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		DrawAmbient(width, height);
		DrawSelection();
		m_objects.DrawOverlay(width, height);
		glDepthMask(GL_TRUE);
		if (m_isReversedZ) s_clipControl(kLowerLeft, kNegativeOneToOne);

		// MSAA를 푼 뒤 창으로 복사
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_sceneTarget);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_resolveTarget);
		glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_READ_FRAMEBUFFER, m_resolveTarget);
		glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
		glBlitFramebuffer(0, 0, width, height, x, y, x + width, y + height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);

		// 편집 화면이 쓰는 상태로 되돌림
		glBindVertexArray(0);
		glActiveTexture(GL_TEXTURE0);
		glDisable(GL_CULL_FACE);
		glDepthFunc(GL_LESS);
		glClearDepthf(1.0f);
		glEnable(GL_POLYGON_OFFSET_FILL);
		glPolygonOffset(1.0f, 1.0f);

		// 성능 표시에 쓰는 값
		int64_t terrainBytes = static_cast<int64_t>(m_terrain.size()) * (kGridStride * kGridStride * 2 + kGridSize * kGridSize * 2);
		PerfStats::Get().m_tileMemoryBytes = m_imageBytes + m_buildingBytes + terrainBytes;
		PerfStats::Get().m_extra = "terrain " + std::to_string(m_visibleTerrain.size()) + " building " + std::to_string(m_visibleBuildings.size())
			+ " near " + std::to_string(m_nearest) + " far " + std::to_string(m_farthest);
		RemoveOldTiles();
	}
#pragma endregion

#pragma region 고르기

	// 읽어 둔 가장 자세한 지형의 높이. 읽은 것이 없으면 0
	float WorldScene::GetGroundHeight(double longitude, double latitude) const
	{
		if (std::abs(latitude) > 85.05) return GetPoleHeight(longitude, latitude);
		glm::dvec2 position = Geo::LonLatToTile({ longitude, latitude }, kTerrainMaxZoom);
		TileKey foundKey;
		TileKey key{ kTerrainMaxZoom, static_cast<int32_t>(std::floor(position.x)), static_cast<int32_t>(std::floor(position.y)) };
		const TerrainEntry* terrain = FindTerrain(key, foundKey);
		if (!terrain) return 0.0f;
		double scale = std::ldexp(1.0, foundKey.z - kTerrainMaxZoom);
		return InterpolateHeight(terrain->data->tile, position.x * scale - foundKey.x, position.y * scale - foundKey.y);
	}

	// 화면 위치에 보이는 지형·건물
	PickResult WorldScene::Pick(double ndcX, double ndcY) const { return Raycast(m_camera.m_eye, m_camera.GetRay(ndcX, ndcY), 1.0e8); }

	// 광선이 가장 먼저 만나는 지형이나 건물을 찾는다
	PickResult WorldScene::Raycast(const glm::dvec3& origin, const glm::dvec3& direction, double maxDistance) const
	{
		PickResult result;
		// 가장 높은 땅·건물보다 위에 있으면 그 높이까지 건너뜀
		double distance = 0.0, limit = maxDistance; // 광선을 따라 잰 거리의 시작과 끝
		glm::dvec3 hit;
		const double ceiling = m_worldFile.empty() ? 3000.0 : 9000.0; // 가장 높은 산보다 위
		if (m_frame.ToLonLat(origin).z > ceiling) {
			if (!WorldCamera::HitSurface(m_frame, origin, direction, ceiling, hit)) return result;
			distance = glm::length(hit - origin);
		}
		if (WorldCamera::HitSurface(m_frame, origin, direction, -100.0, hit)) limit = (std::min)(limit, glm::length(hit - origin));
		else limit = (std::min)(limit, distance + 200000.0);
		const double start = distance;

		// 지형: 땅에서 높이 떨어져 있을수록 크게 전진하고, 땅속으로 들어가면 절반씩 좁혀 만나는 점을 찾음
		auto getHeightAboveGround = [&](double rayDistance) {
			glm::dvec3 lonLat = m_frame.ToLonLat(origin + direction * rayDistance);
			return lonLat.z - GetGroundHeight(lonLat.x, lonLat.y);
		};
		double previous       = distance;
		double groundDistance = -1.0; // 땅과 만나는 거리. 만나지 않으면 음수
		for (int32_t i = 0; i < 4000 && distance <= limit; i++) {
			double gap = getHeightAboveGround(distance);
			if (gap <= 0.0) {
				double aboveDistance = previous, belowDistance = distance;
				for (int32_t j = 0; j < 24; j++) {
					double middle = (aboveDistance + belowDistance) * 0.5;
					(getHeightAboveGround(middle) > 0.0 ? aboveDistance : belowDistance) = middle;
				}
				groundDistance = belowDistance;
				break;
			}
			previous = distance;
			distance += std::clamp(gap * 0.5, 1.0 + distance * 0.0005, 2000.0);
		}
		double end = groundDistance >= 0.0 ? groundDistance : (std::min)(limit, start + 60000.0);
		if (groundDistance >= 0.0) { result.isHit = true; result.distance = groundDistance; }

		// 건물: 화면에 있는 타일에서 광선과 벽·지붕이 만나는 가장 가까운 점
		for (const DrawNode& node : m_visibleBuildings) {
			auto found = m_buildings.find(node.key.GetId());
			if (found == m_buildings.end() || !found->second.data) continue;
			const BuildingData& data = *found->second.data;
			double stop  = result.isHit ? (std::min)(end, result.distance) : end;
			double begin = start;
			glm::dvec3 boxHit;
			// 내려다볼 때는 이 타일의 가장 높은 건물보다 위인 구간을 건너뜀
			if (glm::dot(direction, m_frame.GetUp(m_frame.ToLonLat(origin))) < -1e-4
				&& WorldCamera::HitSurface(m_frame, origin, direction, data.maxHeight + 5.0, boxHit)) {
				glm::dvec3 toHit = boxHit - origin;
				if (glm::dot(toHit, direction) > 0.0 && m_frame.ToLonLat(origin).z > data.maxHeight + 5.0) begin = (std::max)(begin, glm::length(toHit));
			}
			if (begin >= stop) continue;
			auto getTilePosition = [&](double rayDistance) { // 타일 가운데가 0, 한 변 = 1, 북쪽이 +
				glm::dvec3 lonLat = m_frame.ToLonLat(origin + direction * rayDistance);
				glm::dvec2 tilePosition = Geo::LonLatToTile(glm::dvec2(lonLat), node.key.z);
				return glm::dvec3(tilePosition.x - node.key.x - 0.5, 0.5 - (tilePosition.y - node.key.y), lonLat.z);
			};
			// 타일 안을 지나는 구간만 남긴 뒤 직선으로 다룸
			const double range = data.tile.header.range;
			glm::dvec3 localStart = getTilePosition(begin), localEnd = getTilePosition(stop);
			double enterRatio = 0.0, exitRatio = 1.0; // begin~stop 가운데 타일 안인 구간
			for (int axis = 0; axis < 2; axis++) {
				double axisDelta = localEnd[axis] - localStart[axis];
				if (std::abs(axisDelta) < 1e-12) { // 이 축으로는 움직이지 않음
					if (std::abs(localStart[axis]) > range) exitRatio = -1.0;
					continue;
				}
				double ratio0 = (-range - localStart[axis]) / axisDelta, ratio1 = (range - localStart[axis]) / axisDelta;
				enterRatio = (std::max)(enterRatio, (std::min)(ratio0, ratio1));
				exitRatio  = (std::min)(exitRatio, (std::max)(ratio0, ratio1));
			}
			if (enterRatio > exitRatio) continue;
			double from = begin + (stop - begin) * enterRatio, to = begin + (stop - begin) * exitRatio;
			localStart = getTilePosition(from);
			localEnd   = getTilePosition(to);

			// 건물마다 벽, 지붕 순서로 확인. ratio는 from~to 사이의 위치 (0~1)
			const double unit = 32767.0 / range; // 타일 좌표 -> 저장된 정수 좌표
			glm::dvec2 rayStart = glm::dvec2(localStart) * unit;
			glm::dvec2 rayDelta = glm::dvec2(localEnd - localStart) * unit;
			double   bestRatio = 1.0 + 1e-9;
			uint32_t bestIndex = UINT32_MAX;
			size_t pointOffset = 0, ringOffset = 0; // 이 건물의 첫 꼭짓점과 첫 고리
			for (uint32_t index = 0; index < data.tile.records.size(); index++) {
				const BuildingRecord& record = data.tile.records[index];
				const int16_t* positions = &data.tile.positions[pointOffset * 2];
				const double roofHeight = record.ground + record.height, baseHeight = record.lowest - 0.5;
				if (!m_styles.IsDefault() && m_styles.GetStyle(record, found->second.facts.empty() ? nullptr : &found->second.facts[index]).a
					== BuildingStyles::kHidden) { // 숨긴 건물은 지나감
					pointOffset += record.vertexCount;
					ringOffset  += record.ringCount;
					continue;
				}
				double roofRatio = std::abs(localEnd.z - localStart.z) > 1e-9 ? (roofHeight - localStart.z) / (localEnd.z - localStart.z) : -1.0;
				glm::dvec2 roofPoint = rayStart + rayDelta * roofRatio; // 지붕 높이를 지나는 점
				bool isInside = false; // roofPoint가 외곽선 안인지 (변을 지난 횟수가 홀수)
				uint32_t firstPoint = 0;
				for (uint32_t ringIndex = 0; ringIndex < record.ringCount; ringIndex++) {
					uint32_t pointCount = data.tile.ringSizes[ringOffset + ringIndex];
					for (uint32_t i = 0; i < pointCount; i++) {
						glm::dvec2 edgeStart(positions[(firstPoint + i) * 2], positions[(firstPoint + i) * 2 + 1]);
						glm::dvec2 edgeEnd(positions[(firstPoint + (i + 1) % pointCount) * 2], positions[(firstPoint + (i + 1) % pointCount) * 2 + 1]);
						glm::dvec2 edge = edgeEnd - edgeStart;
						if ((edgeStart.y > roofPoint.y) != (edgeEnd.y > roofPoint.y)
							&& roofPoint.x < edgeStart.x + edge.x * (roofPoint.y - edgeStart.y) / edge.y) isInside = !isInside;
						double cross = rayDelta.x * edge.y - rayDelta.y * edge.x;
						if (std::abs(cross) < 1e-9) continue; // 벽과 나란함
						glm::dvec2 offset = edgeStart - rayStart;
						double rayRatio  = (offset.x * edge.y - offset.y * edge.x) / cross;
						double edgeRatio = (offset.x * rayDelta.y - offset.y * rayDelta.x) / cross;
						if (rayRatio < 0.0 || rayRatio >= bestRatio || edgeRatio < 0.0 || edgeRatio > 1.0) continue;
						double hitHeight = localStart.z + (localEnd.z - localStart.z) * rayRatio;
						if (hitHeight >= baseHeight && hitHeight <= roofHeight) { bestRatio = rayRatio; bestIndex = index; }
					}
					firstPoint += pointCount;
				}
				if (isInside && roofRatio >= 0.0 && roofRatio < bestRatio) { bestRatio = roofRatio; bestIndex = index; }
				pointOffset += record.vertexCount;
				ringOffset  += record.ringCount;
			}
			if (bestIndex == UINT32_MAX) continue;
			result.isHit = result.isBuilding = true;
			result.distance      = from + (to - from) * bestRatio;
			result.tile          = node.key;
			result.buildingIndex = bestIndex;
			result.building      = data.tile.records[bestIndex];
		}
		if (result.isHit) result.lonLat = m_frame.ToLonLat(origin + direction * result.distance);
		return result;
	}

	// 고른 건물의 면과 모서리를 따로 만들어 강조
	void WorldScene::Select(const PickResult& pick)
	{
		m_selected = pick;
		m_selectedFacts.clear();
		m_selectTriangles = m_selectLines = 0;
		ReDraw();
		auto found = m_buildings.find(pick.tile.GetId());
		if (!pick.isBuilding || found == m_buildings.end() || !found->second.data) return;
		const BuildingTile& tile = found->second.data->tile;

		// 이 건물의 꼭짓점, 고리, 인덱스가 시작하는 위치
		size_t pointOffset = 0, ringOffset = 0, indexOffset = 0;
		for (uint32_t i = 0; i < pick.buildingIndex; i++) {
			pointOffset += tile.records[i].vertexCount;
			ringOffset  += tile.records[i].ringCount;
			indexOffset += tile.records[i].indexCount;
		}
		const BuildingRecord& record = tile.records[pick.buildingIndex];
		const float scale = tile.header.range / 32767.0f; // 저장된 정수 좌표 -> 타일 좌표
		const float roofHeight = record.ground + record.height, baseHeight = record.lowest;
		auto getPosition = [&](uint32_t pointIndex, float height) {
			return glm::vec3(tile.positions[(pointOffset + pointIndex) * 2] * scale, tile.positions[(pointOffset + pointIndex) * 2 + 1] * scale, height);
		};

		// 지붕, 벽, 모서리 선
		std::vector<glm::vec3> triangles, lines;
		for (uint32_t i = 0; i < record.indexCount; i++) triangles.push_back(getPosition(tile.indices[indexOffset + i], roofHeight));
		uint32_t firstPoint = 0;
		for (uint32_t ringIndex = 0; ringIndex < record.ringCount; ringIndex++) {
			uint32_t pointCount = tile.ringSizes[ringOffset + ringIndex];
			for (uint32_t i = 0; i < pointCount; i++) {
				uint32_t current = firstPoint + i;
				uint32_t next    = firstPoint + (i + 1) % pointCount;
				for (const glm::vec3& vertex : { getPosition(current, baseHeight), getPosition(next, baseHeight), getPosition(next, roofHeight),
					getPosition(current, baseHeight), getPosition(next, roofHeight), getPosition(current, roofHeight) }) triangles.push_back(vertex);
				for (const glm::vec3& vertex : { getPosition(current, roofHeight), getPosition(next, roofHeight),
					getPosition(current, baseHeight), getPosition(current, roofHeight) }) lines.push_back(vertex);
			}
			firstPoint += pointCount;
		}

		// GPU로 올리기 (삼각형 뒤에 선을 이어 붙임)
		m_selectTriangles = static_cast<int32_t>(triangles.size());
		m_selectLines = static_cast<int32_t>(lines.size());
		triangles.insert(triangles.end(), lines.begin(), lines.end());
		if (!m_selectVao) { glGenVertexArrays(1, &m_selectVao); glGenBuffers(1, &m_selectBuffer); }
		glBindVertexArray(m_selectVao);
		glBindBuffer(GL_ARRAY_BUFFER, m_selectBuffer);
		glBufferData(GL_ARRAY_BUFFER, triangles.size() * sizeof(glm::vec3), triangles.data(), GL_DYNAMIC_DRAW);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
		glBindVertexArray(0);
	}
#pragma endregion
}
