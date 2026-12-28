#pragma once
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include "World/GlUtil.h"
#include "World/Objects.h"
#include "World/TileLoader.h"
#include "World/WorldCamera.h"

namespace World
{
	constexpr int32_t kCascadeCount = 3;

	struct WorldSettings
	{
		bool     isGlobe = false;
		MapStyle mapStyle = MapStyle::Base;
		bool     isShowMap = true, isShowBuilding = true, isShowShadow = true, isShowFog = true;
		bool     isShowAmbient = true; // 건물 사이 구석을 어둡게 (그림자를 켰을 때만)
		double   hour = 14.0;      // 한국 시각
		int32_t  dayOfYear = 266;  // 9월 23일
		int32_t  samples = 4;      // MSAA
		double   detail = 1.0;     // 클수록 자세한 타일을 멀리까지 사용
		glm::dvec4 area{ -180.0, -90.0, 180.0, 90.0 }; // 그릴 범위 (서, 남, 동, 북). 콘텐츠에 필요한 곳만 읽을 때 좁힘
		int32_t  maxZoom = 19;     // 이보다 자세한 타일은 읽지 않음
		bool IsInArea(const TileKey& key) const
		{
			glm::dvec2 northWest = Geo::TileToLonLat({ key.x * 1.0, key.y * 1.0 }, key.z), southEast = Geo::TileToLonLat({ key.x + 1.0, key.y + 1.0 }, key.z);
			return southEast.x > area.x && northWest.x < area.z && northWest.y > area.y && southEast.y < area.w;
		}
	};

	// 모든 셰이더가 함께 쓰는 값 (std140 유니폼 버퍼). 위치는 모두 카메라 기준
	struct FrameUniforms
	{
		glm::mat4 viewProjection, inverseViewProjection;
		glm::mat4 cascade[kCascadeCount];  // 위치 -> 그림자 맵 위치(0~1)와 깊이
		glm::vec4 cascadeFar;              // 단계별 끝나는 거리, w: 그림자 맵 한 칸 크기(0~1)
		glm::vec4 cascadeTexel;            // 단계별 그림자 맵 한 칸의 실제 크기(m), w: 그림자 사용 여부
		glm::vec4 sunDirection;            // w: 낮 정도 (0 밤 ~ 1 낮)
		glm::vec4 sunColor, skyLight, groundLight;
		glm::vec4 fogColor;                // w: 거리당 짙어지는 정도
		glm::vec4 zenithColor;             // w: 카메라 높이
		glm::vec4 up;                      // 카메라 위치의 위쪽, w: 시간(초)
		glm::vec4 earthCenter;             // 지구일 때 지구 중심, w: 반지름 (평면이면 0)
	};

	struct PickResult
	{
		bool isHit = false;
		glm::dvec3 lonLat{ 0.0 };                 // 맞은 위치 (경도, 위도, 높이)
		double distance = 0.0;
		bool isBuilding = false;
		TileKey tile; uint32_t buildingIndex = 0; // 건물 타일 안 번호
		BuildingRecord building{};
	};

	class WorldScene
	{
	public:
		~WorldScene() { Shutdown(); }
		bool Initialize(const std::wstring& tileFile, const std::wstring& worldFile, const std::wstring& apiKey); // GL 컨텍스트가 연결된 상태에서 호출
		void Shutdown();
		void Render(int32_t x, int32_t y, int32_t width, int32_t height); // 창 안 그릴 영역
		bool IsIdle() const { return m_isIdle; }                          // 보이는 타일을 모두 읽었는지
		bool NeedRedraw() const { return m_needRedraw || !m_isIdle || !(m_camera == m_drawnCamera) || IsRetryTime() || m_objects.IsChanged() || m_drawnStyles != m_styles.GetRevision(); }
		void ReDraw() { m_needRedraw = true; }

		WorldCamera&   GetCamera() { return m_camera; }
		WorldFrame&    GetFrame()  { return m_frame; }
		WorldSettings& GetSettings() { return m_settings; }
		Objects&       GetItems() { return m_objects; }            // 콘텐츠가 올린 물체·선·글자
		HeightReader&  GetHeights() { return m_heights; }          // 화면과 상관없는 정확한 땅 높이
		bool IsBeyondHorizon(const glm::dvec3& world) const;    // 지구에 가려 안 보이는지
		void ApplySettings();                                   // 설정을 바꾼 뒤 호출
		float      GetGroundHeight(double longitude, double latitude) const;  // 지금 읽어 둔 가장 자세한 지형의 높이
		PickResult Pick(double ndcX, double ndcY) const;        // 화면 위치(-1~1)에 보이는 지형·건물
		PickResult Raycast(const glm::dvec3& origin, const glm::dvec3& direction, double maxDistance) const;
		void Select(const PickResult& pick);                    // 고른 건물 강조
		const PickResult& GetSelected() const { return m_selected; }
		BuildingStyles& GetStyles() { return m_styles; }           // 건물별 색·숨김. 바꾸면 다음 화면에 반영
		void SetFactsReader(FactsReader read);                  // 사용승인 연도처럼 타일에 없는 속성을 읽는 방법
		const std::string& GetTileFile() const { return m_tileFile; }
		void ReloadBuildings(); // 타일 파일의 건물이 바뀌었을 때 다시 읽음
		const std::string& GetWorldFile() const { return m_worldFile; }

	private:
		struct TerrainEntry  { std::unique_ptr<TerrainData> data; GLuint heights = 0, normals = 0; uint64_t used = 0; };
		struct BuildingEntry { std::unique_ptr<BuildingData> data; GLuint vao = 0, vertexBuffer = 0, indexBuffer = 0; int32_t indexCount = 0; int64_t bytes = 0; uint64_t used = 0;
			std::vector<BuildingFacts> facts; GLuint styles = 0; uint32_t stylesRevision = 0; }; // styles: 건물마다 한 칸인 색 그림. 모두 기본 색이면 0
		struct ImageEntry    { GLuint texture = 0; int64_t bytes = 0; uint64_t used = 0; double failedAt = -1.0; };
		struct NodeInfo      { TilePatch patch; uint64_t used = 0; };
		struct DrawNode      { TileKey key; const TilePatch* patch; float distance; };
		struct Box { glm::vec3 center, axis[3], half; }; // 카메라 기준 기울어진 상자
		struct CullVolume // 카메라 기준 평면들 (안쪽이 양수)
		{
			glm::vec4 planes[8]; int32_t count = 0;
		};
		struct Cascade { glm::mat4 render; CullVolume volume; float radius = 0.0f; };

		const TilePatch& GetPatch(const TileKey& key);
		void ReceiveTiles();
		void RemoveOldTiles();
		void UpdateSun();
		void UpdateProjection(int32_t width, int32_t height);
		void UpdateCascades(double viewDistance);
		Box  MakeBox(const TilePatch& patch, float minHeight, float maxHeight) const;
		bool IsNodeVisible(const TileKey& key, const TilePatch& patch, float minHeight, float maxHeight, const CullVolume& volume, float& distance, float widen = 1.0f) const; // 보이면 true. widen: 타일 밖으로 나온 건물까지 넣도록 옆으로 넓힘
		bool IsRetryTime() const;                            // 받지 못한 그림을 다시 받을 때가 됐는지
		GLuint FindImage(const TileKey& key, glm::vec4& rect); // 이 타일에 입힐 그림. 없으면 상위 타일의 해당 부분
		int32_t GetStyleMinZoom() const;
		void CreatePoles();
		void DrawPoles();
		void SelectTerrain(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting);
		void SelectBuildings(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting);
		bool CollectBuilding(const TileKey& key, const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting);
		void DrawTerrain(Program& program, const std::vector<DrawNode>& nodes, bool isShadow);
		void DrawBuildings(Program& program, const std::vector<DrawNode>& nodes, bool isShadow);
		void UpdateStyles(BuildingEntry& entry);
		void Release(BuildingEntry& entry);
		void DrawSelection();
		void DrawAmbient(int32_t width, int32_t height);
		void SetPatch(Program& program, const TilePatch& patch);
		const TerrainEntry* FindTerrain(const TileKey& key, TileKey& found) const; // 자신이나 가장 가까운 상위 타일
		void CreateGrids();
		void ResizeTargets(int32_t width, int32_t height);
		std::vector<TileKey> GetRootTiles() const;

		WorldFrame    m_frame;
		WorldCamera   m_camera, m_drawnCamera;
		WorldSettings m_settings;
		FrameUniforms m_uniforms{};
		std::string   m_tileFile, m_worldFile; // 우리나라 타일, 전 세계 타일(없으면 빈 글자)
		std::wstring  m_apiKey;
		bool     m_isReady = false, m_isIdle = false, m_needRedraw = true;
		uint64_t m_frameNumber = 0;
		double   m_pixelsPerRadian = 1000.0; // 1라디안이 화면에서 차지하는 픽셀
		float    m_nearest = 1.0f, m_farthest = 1000.0f; // 이번 프레임에 보이는 타일까지의 거리

		TileQueue<TerrainData>  m_terrainQueue;
		TileQueue<BuildingData> m_buildingQueue;
		TileQueue<ImageData>    m_imageQueue;
		TileQueue<std::vector<BuildingFacts>> m_factsQueue;
		FactsReader m_factsReader;
		BuildingStyles m_styles;
		uint32_t m_drawnStyles = 0; // 마지막으로 그린 색의 Revision
		std::shared_ptr<Downloads> m_downloads;
		double m_retryAt = -1.0; // 받지 못한 그림을 다시 받을 시각
		std::vector<TileQueue<TerrainData>::Request>  m_terrainRequests;
		std::vector<TileQueue<BuildingData>::Request> m_buildingRequests;
		std::vector<TileQueue<ImageData>::Request>    m_imageRequests;
		std::vector<TileQueue<std::vector<BuildingFacts>>::Request> m_factsRequests;
		std::unordered_map<int64_t, TerrainEntry>  m_terrain;   // 파일에 없는 타일도 빈 항목으로 기억
		std::unordered_map<int64_t, BuildingEntry> m_buildings;
		std::unordered_map<int64_t, ImageEntry>    m_images;
		std::unordered_map<int64_t, NodeInfo>      m_patches;
		int64_t m_buildingBytes = 0, m_imageBytes = 0;

		std::vector<DrawNode> m_visibleTerrain, m_visibleBuildings, m_shadowTerrain[kCascadeCount], m_shadowBuildings[kCascadeCount];
		CullVolume m_viewVolume;
		Cascade    m_cascades[kCascadeCount];
		int32_t    m_cascadeCount = kCascadeCount; // 이번 프레임에 쓰는 그림자 맵 수

		Program m_terrainProgram, m_buildingProgram, m_terrainShadow, m_buildingShadow, m_skyProgram, m_selectProgram, m_poleProgram, m_ambientProgram, m_ambientApply;
		GLuint  m_uniformBuffer = 0, m_emptyVao = 0, m_whiteTexture = 0, m_seaHeights = 0, m_seaNormals = 0;
		struct Grid { GLuint vao = 0, vertexBuffer = 0, indexBuffer = 0; int32_t indexCount = 0; } m_grids[7]; // 한 변 1, 2, 4 ... 64칸
		GLuint  m_sceneTarget = 0, m_sceneColor = 0, m_sceneDepth = 0, m_resolveTarget = 0, m_resolveColor = 0;
		int32_t m_targetWidth = 0, m_targetHeight = 0, m_targetSamples = 0;
		GLuint  m_depthTarget = 0, m_depthMap = 0, m_ambientTarget = 0, m_ambientMap = 0;
		GLuint  m_shadowTarget = 0, m_shadowMap = 0;
		bool    m_isReversedZ = false; // EXT_clip_control이 있으면 먼 곳까지 정밀한 거꾸로 된 깊이 사용

		// 웹 메르카토르 타일이 없는 위도 85.05도 너머를 덮는 둥근 면 (0 북극, 1 남극)
		struct Pole { GLuint vao = 0, buffers[2] = {}, texture = 0; int32_t indexCount = 0; std::vector<float> heights; glm::dvec3 center{ 0.0 }; bool isVisible = false; } m_poles[2];
		float GetPoleHeight(double longitude, double latitude) const;

		Objects      m_objects;
		HeightReader m_heights;
		PickResult m_selected;
		GLuint m_selectVao = 0, m_selectBuffer = 0; int32_t m_selectTriangles = 0, m_selectLines = 0; // 정점 수
	};
}
