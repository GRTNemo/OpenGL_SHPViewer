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
	constexpr int32_t kCascadeCount = 3; // 그림자 맵 단계 수
	constexpr int32_t kMaxImages    = 4; // 한 곳에 겹쳐 그릴 수 있는 지도 그림 수. terrain.vert, terrain.frag와 같은 값

	// 화면 설정. 바꾼 뒤 WorldScene::ApplySettings를 부름
	struct WorldSettings
	{
		bool       isGlobe        = false;             // true면 둥근 지구, false면 평면 지도
		MapLayers  layers         = MapLayers::MakeDefault(); // 겹쳐 그리는 지도 그림과 건물

		// 실제 지구처럼 보이게 하는 것들. 콘텐츠에 필요 없으면 하나씩 끔
		bool       isShowRelief   = true;              // 땅의 높낮이. 끄면 걷기·물리·높이 재기도 평평한 땅으로 계산 (물리를 시작하기 전에 바꿔야 함)
		bool       isShowWave     = true;              // 바다의 물결과 반사
		bool       isShowSky      = true;              // 하늘, 해, 우주에서 보이는 공기 띠. 끄면 background로 칠함
		bool       isShowDayNight = true;              // 시각과 날짜에 따른 밝기. 끄면 늘 낮
		bool       isShowShadow   = true;              // 그림자
		bool       isShowAmbient  = true;              // 건물 사이 구석을 어둡게
		bool       isShowFog      = true;              // 먼 곳을 뿌옇게
		glm::vec3  background{ 0.80f, 0.86f, 0.92f };  // 하늘을 껐을 때의 바탕색

		double     hour           = 14.0;              // 한국 시각
		int32_t    dayOfYear      = 266;               // 9월 23일
		int32_t    samples        = 4;                 // MSAA
		double     detail         = 1.0;               // 클수록 자세한 타일을 멀리까지 사용
		glm::dvec4 area{ -180.0, -90.0, 180.0, 90.0 }; // 그릴 범위 (서, 남, 동, 북). 콘텐츠에 필요한 곳만 읽을 때 좁힘
		int32_t    maxZoom        = 19;                // 이보다 자세한 타일은 읽지 않음
		double     minClearance   = 2.0;               // 카메라가 땅에서 떨어져 있을 최소 높이 (m)

		void ShowEarth(bool isShown); // 위의 지구 표현을 한 번에 켜고 끔

		bool IsInArea(const TileKey& key) const // 타일이 그릴 범위와 겹치는지
		{
			glm::dvec2 northWest = Geo::TileToLonLat({ key.x * 1.0, key.y * 1.0 }, key.z);
			glm::dvec2 southEast = Geo::TileToLonLat({ key.x + 1.0, key.y + 1.0 }, key.z);
			return southEast.x > area.x && northWest.x < area.z && northWest.y > area.y && southEast.y < area.w;
		}
	};

	// 실제 지구처럼 보이게 하는 것 하나. 화면의 목록과 검사 명령이 이 표를 함께 씀
	struct EarthFeature
	{
		const char*    id;      // 바뀌지 않는 이름
		const wchar_t* name;    // 화면에 보이는 이름
		bool WorldSettings::* isShown;
	};
	inline constexpr EarthFeature kEarthFeatures[] = {
		{ "relief",   L"땅의 높낮이",     &WorldSettings::isShowRelief },
		{ "wave",     L"바다 물결과 반사", &WorldSettings::isShowWave },
		{ "sky",      L"하늘과 해",       &WorldSettings::isShowSky },
		{ "daynight", L"낮과 밤",         &WorldSettings::isShowDayNight },
		{ "shadow",   L"그림자",          &WorldSettings::isShowShadow },
		{ "ambient",  L"구석 그늘",       &WorldSettings::isShowAmbient },
		{ "fog",      L"안개",            &WorldSettings::isShowFog },
	};
	inline void WorldSettings::ShowEarth(bool isShown)
	{
		for (const EarthFeature& feature : kEarthFeatures) this->*feature.isShown = isShown;
	}

	// 모든 셰이더가 함께 쓰는 값 (std140 유니폼 버퍼). 위치는 모두 카메라 기준
	struct FrameUniforms
	{
		glm::mat4 viewProjection;          // 위치 -> 화면
		glm::mat4 inverseViewProjection;   // 화면 -> 위치
		glm::mat4 cascade[kCascadeCount];  // 위치 -> 그림자 맵 위치(0~1)와 깊이
		glm::vec4 cascadeFar;              // 단계별 끝나는 거리, w: 그림자 맵 한 칸 크기(0~1)
		glm::vec4 cascadeTexel;            // 단계별 그림자 맵 한 칸의 실제 크기(m), w: 그림자 사용 여부
		glm::vec4 sunDirection;            // w: 낮 정도 (0 밤 ~ 1 낮)
		glm::vec4 sunColor;                // 햇빛 색, w: 우주에서 보는 정도 (0 땅 ~ 1 우주)
		glm::vec4 skyLight;                // 하늘에서 오는 빛
		glm::vec4 groundLight;             // 땅에서 되비치는 빛
		glm::vec4 fogColor;                // w: 거리당 짙어지는 정도
		glm::vec4 zenithColor;             // 머리 위 하늘 색, w: 카메라 높이
		glm::vec4 up;                      // 카메라 위치의 위쪽, w: 시간(초)
		glm::vec4 earthCenter;             // 지구일 때 지구 중심, w: 반지름 (평면이면 0)
		glm::vec4 look;                    // 켠 것은 1: x 물결, y 하늘, z 낮과 밤
	};

	// 광선이 맞은 지형이나 건물
	struct PickResult
	{
		bool           isHit = false;
		glm::dvec3     lonLat{ 0.0 };         // 맞은 위치 (경도, 위도, 높이)
		double         distance   = 0.0;      // 광선 시작점에서 맞은 위치까지
		bool           isBuilding = false;    // false면 지형
		TileKey        tile;                  // 건물이 들어 있는 타일
		uint32_t       buildingIndex = 0;     // 건물 타일 안 번호
		BuildingRecord building{};            // 맞은 건물의 기록
	};

	// 3D 지도 화면. 보이는 타일을 골라 읽고 그린다
	class WorldScene
	{
	public:
		~WorldScene() { Shutdown(); }
		bool Initialize(const std::wstring& tileFile, const std::wstring& worldFile, const std::wstring& apiKey); // GL 컨텍스트가 연결된 상태에서 호출
		void Shutdown();                                                  // 읽기 스레드를 멈추고 GPU 자원 해제
		void Render(int32_t x, int32_t y, int32_t width, int32_t height); // 창 안 그릴 영역
		bool IsIdle() const { return m_isIdle; }                          // 보이는 타일을 모두 읽었는지
		bool NeedRedraw() const                                           // 다시 그릴 것이 남았는지
		{
			return m_needRedraw || !m_isIdle || !(m_camera == m_drawnCamera) || IsRetryTime() || m_objects.IsChanged()
				|| m_drawnStyles != m_styles.GetRevision();
		}
		void ReDraw() { m_needRedraw = true; }                            // 다음에 다시 그리게 함

		WorldCamera&   GetCamera()   { return m_camera; }
		WorldFrame&    GetFrame()    { return m_frame; }        // 평면·지구 좌표계
		WorldSettings& GetSettings() { return m_settings; }
		Objects&       GetItems()    { return m_objects; }      // 콘텐츠가 올린 물체·선·글자
		HeightReader&  GetHeights();                            // 화면과 상관없는 정확한 땅 높이
		bool IsBeyondHorizon(const glm::dvec3& world) const;    // 지구에 가려 안 보이는지
		void ApplySettings();                                   // 설정을 바꾼 뒤 호출
		void ReturnToKorea(); // 카메라가 평면 지도에 없는 곳에 있으면 한국으로 옮김
		float      GetGroundHeight(double longitude, double latitude) const; // 지금 읽어 둔 가장 자세한 지형의 높이
		PickResult Pick(double ndcX, double ndcY) const;        // 화면 위치(-1~1)에 보이는 지형·건물
		PickResult Raycast(const glm::dvec3& origin, const glm::dvec3& direction, double maxDistance) const; // 광선이 처음 만나는 지형·건물
		void Select(const PickResult& pick);                    // 고른 건물 강조
		const PickResult& GetSelected() const { return m_selected; }
		BuildingStyles& GetStyles() { return m_styles; }        // 건물별 색·숨김. 바꾸면 다음 화면에 반영
		void SetFactsReader(FactsReader read);                  // 사용승인 연도처럼 타일에 없는 속성을 읽는 방법
		const std::string& GetTileFile() const { return m_tileFile; }
		void ReloadBuildings();                                 // 타일 파일의 건물이 바뀌었을 때 다시 읽음
		const std::string& GetWorldFile() const { return m_worldFile; }
		std::wstring GetImageError() const;                     // 켜 둔 지도 그림을 받지 못하는 이유. 없으면 빈 글
		std::wstring GetCredits() const;                        // 켜 둔 지도 그림의 출처를 쉼표로 이은 글

	private:
		// 읽어 둔 타일. used는 마지막으로 쓴 프레임 번호
		struct TerrainEntry
		{
			std::unique_ptr<TerrainData> data; // 파일에 없는 타일이면 nullptr
			GLuint   heights = 0;              // 높이 그림
			GLuint   normals = 0;              // 기울기 그림
			uint64_t used    = 0;
		};
		struct BuildingEntry
		{
			std::unique_ptr<BuildingData> data; // 파일에 없거나 건물이 없는 타일이면 nullptr
			GLuint   vao          = 0;
			GLuint   vertexBuffer = 0;
			GLuint   indexBuffer  = 0;
			int32_t  indexCount   = 0;
			int64_t  bytes        = 0;          // GPU 메모리 크기
			uint64_t used         = 0;
			std::vector<BuildingFacts> facts;   // 건물마다 하나. 아직 읽지 않았으면 비어 있음
			GLuint   styles         = 0;        // 건물마다 한 칸인 색 그림. 모두 기본 색이면 0
			uint32_t stylesRevision = 0;        // styles를 만들 때의 색 Revision
		};
		struct ImageEntry
		{
			GLuint   texture  = 0;    // 서버에 없는 그림이면 0
			int64_t  bytes    = 0;    // GPU 메모리 크기 (밉맵 포함)
			uint64_t used     = 0;
			double   failedAt = -1.0; // 받지 못한 시각(초). 음수면 실패하지 않음
		};
		struct ShownImage // 이번 프레임에 쓰는 지도 그림 레이어
		{
			int32_t            number;  // TileKey.layer
			const ImageSource* source;
			float              opacity;
		};
		struct ImagePart // 타일 하나에 입힐 그림 한 장
		{
			GLuint    texture;
			glm::vec4 rect;    // 그림에서 이 타일이 차지하는 부분 (왼쪽, 위, 너비, 높이)
			float     opacity;
			int32_t   zoom;    // 그림의 줌. 작을수록 흐림
		};
		struct NodeInfo // 계산해 둔 타일 모양
		{
			TilePatch patch;
			uint64_t  used = 0;
		};
		struct DrawNode // 그릴 타일
		{
			TileKey          key;
			const TilePatch* patch;    // m_patches 안의 값
			float            distance; // 카메라까지의 거리(m)
		};
		struct Box // 카메라 기준 기울어진 상자
		{
			glm::vec3 center;
			glm::vec3 axis[3]; // 동, 북, 위 방향
			glm::vec3 half;    // 축마다 절반 길이
		};
		struct CullVolume // 카메라 기준 평면들 (안쪽이 양수)
		{
			glm::vec4 planes[8];
			int32_t   count = 0; // 쓰는 평면 수
		};
		struct Cascade // 그림자 맵 한 장
		{
			glm::mat4  render; // 위치 -> 그림자 맵에 그릴 위치
			CullVolume volume; // 그림자를 드리울 수 있는 범위
		};

		const TilePatch& GetPatch(const TileKey& key); // 타일의 위치와 굽은 모양
		void ReceiveTiles();   // 읽기가 끝난 타일을 GPU로 올림
		void RemoveOldTiles(); // 오래 쓰지 않은 타일 지우기
		void UpdateSun();      // 태양 방향과 하늘빛
		void UpdateProjection(int32_t width, int32_t height); // 가까운 면과 먼 면, 투영 행렬
		void UpdateCascades(double viewDistance); // viewDistance(m)까지 덮는 그림자 맵 배치
		Box  MakeBox(const TilePatch& patch, float minHeight, float maxHeight) const; // 타일을 감싸는 상자
		bool IsNodeVisible(const TileKey& key, const TilePatch& patch, float minHeight, float maxHeight, const CullVolume& volume,
			float& distance, float widen = 1.0f) const; // 보이면 true. widen: 타일 밖으로 나온 건물까지 넣도록 옆으로 넓힘
		bool IsRetryTime() const;                            // 받지 못한 그림을 다시 받을 때가 됐는지
		void UpdateShownImages();                            // 켜 둔 레이어에서 이번 프레임에 쓸 지도 그림을 고름
		ImagePart FindImage(const TileKey& node, const ShownImage& shown); // 이 타일에 입힐 그림. 없으면 상위 타일의 해당 부분
		bool HasNoImage(const TileKey& node, const ShownImage& shown, int32_t zoom) const; // 이 타일이 있는 곳에 그 줌의 그림이 원래 없는지
		int32_t FindImages(const TileKey& node, ImagePart (&parts)[kMaxImages]);         // 이 타일에 겹쳐 입힐 그림들 (위에 놓인 것부터)
		void SetImages(Program& program, const ImagePart* parts, int32_t count);         // 그림들을 셰이더에 연결
		void RequestImages(const TileKey& node, float priority); // 이 타일에 필요한 그림 요청
		void ReloadTerrain();  // 지형 타일을 모두 버리고 다시 읽음
		void ReleasePoles();
		void CreatePoles();
		void DrawPoles();
		void SelectTerrain(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting);   // isRequesting: 없는 타일을 요청할지
		void SelectBuildings(const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting);
		bool CollectBuilding(const TileKey& key, const CullVolume& volume, std::vector<DrawNode>& nodes, bool isRequesting); // 준비됐으면 true
		void DrawTerrain(Program& program, const std::vector<DrawNode>& nodes, bool isShadow);
		void DrawBuildings(Program& program, const std::vector<DrawNode>& nodes, bool isShadow);
		void UpdateStyles(BuildingEntry& entry); // 건물 색이 바뀌었으면 색 그림을 다시 만듦
		void Release(BuildingEntry& entry);      // GPU 자원 해제
		void DrawSelection();                    // 고른 건물 강조
		void DrawAmbient(int32_t width, int32_t height); // 구석 음영
		void SetPatch(Program& program, const TilePatch& patch); // 타일 모양을 셰이더에 넣음
		const TerrainEntry* FindTerrain(const TileKey& key, TileKey& found) const; // 자신이나 가장 가까운 상위 타일
		void CreateGrids();                               // 지형 격자
		void ResizeTargets(int32_t width, int32_t height); // 화면 버퍼 크기 맞추기
		std::vector<TileKey> GetRootTiles() const;        // 고르기를 시작할 가장 넓은 타일들

		WorldFrame    m_frame;            // 평면·지구 좌표계
		WorldCamera   m_camera;
		WorldCamera   m_drawnCamera;      // 마지막으로 그린 카메라
		WorldSettings m_settings;
		FrameUniforms m_uniforms{};
		std::string   m_tileFile;         // 우리나라 타일
		std::string   m_worldFile;        // 전 세계 타일 (없으면 빈 글자)
		std::wstring  m_apiKey;           // 브이월드 인증키
		bool     m_isFlat          = false;   // 지금 읽어 둔 지형과 건물이 높낮이를 없앤 것인지
		bool     m_isHeightsFlat   = false;   // m_heights가 높낮이를 없앤 것인지
		bool     m_isReady         = false;   // Initialize가 끝났는지
		bool     m_isIdle          = false;   // 요청할 타일이 없는지
		bool     m_needRedraw      = true;
		uint64_t m_frameNumber     = 0;
		double   m_pixelsPerRadian = 1000.0;  // 1라디안이 화면에서 차지하는 픽셀
		float    m_nearest         = 1.0f;    // 이번 프레임에 보이는 가장 가까운 타일까지의 거리
		float    m_farthest        = 1000.0f; // 이번 프레임에 보이는 가장 먼 타일까지의 거리

		// 다른 스레드에서 타일을 읽는 줄
		TileQueue<TerrainData>  m_terrainQueue;
		TileQueue<BuildingData> m_buildingQueue;
		TileQueue<ImageData>    m_imageQueue;
		TileQueue<std::vector<BuildingFacts>> m_factsQueue;
		FactsReader    m_factsReader;              // 건물 속성을 읽는 방법. 없으면 빈 함수
		BuildingStyles m_styles;                   // 건물별 색·숨김
		uint32_t       m_drawnStyles = 0;          // 마지막으로 그린 색의 Revision
		std::shared_ptr<Downloads> m_downloads;    // 받는 중인 그림 요청
		double         m_retryAt = -1.0;           // 받지 못한 그림을 다시 받을 시각

		// 이번 프레임에 요청할 타일
		std::vector<TileQueue<TerrainData>::Request>  m_terrainRequests;
		std::vector<TileQueue<BuildingData>::Request> m_buildingRequests;
		std::vector<TileQueue<ImageData>::Request>    m_imageRequests;
		std::vector<TileQueue<std::vector<BuildingFacts>>::Request> m_factsRequests;

		// 읽어 둔 타일 (TileKey::GetId로 찾음)
		std::unordered_map<int64_t, TerrainEntry>  m_terrain;   // 파일에 없는 타일도 빈 항목으로 기억
		std::unordered_map<int64_t, BuildingEntry> m_buildings;
		std::unordered_map<int64_t, ImageEntry>    m_images;
		std::unordered_map<int64_t, NodeInfo>      m_patches;
		int64_t m_buildingBytes = 0; // m_buildings가 쓰는 GPU 메모리
		int64_t m_imageBytes    = 0; // m_images가 쓰는 GPU 메모리

		// 이번 프레임에 그릴 타일
		std::vector<ShownImage> m_shownImages; // 위에 놓인 것부터
		std::vector<DrawNode> m_visibleTerrain;
		std::vector<DrawNode> m_visibleBuildings;
		std::vector<DrawNode> m_shadowTerrain[kCascadeCount];
		std::vector<DrawNode> m_shadowBuildings[kCascadeCount];
		CullVolume m_viewVolume;                   // 화면에 보이는 범위
		Cascade    m_cascades[kCascadeCount];
		int32_t    m_cascadeCount = kCascadeCount; // 이번 프레임에 쓰는 그림자 맵 수

		// 셰이더
		Program m_terrainProgram;
		Program m_buildingProgram;
		Program m_terrainShadow;  // 그림자 맵용 지형
		Program m_buildingShadow; // 그림자 맵용 건물
		Program m_skyProgram;
		Program m_selectProgram;  // 고른 건물 강조
		Program m_poleProgram;    // 극지방
		Program m_ambientProgram; // 구석 음영 계산
		Program m_ambientApply;   // 구석 음영을 화면에 곱함

		GLuint m_uniformBuffer = 0; // FrameUniforms
		GLuint m_emptyVao      = 0; // 정점 버퍼 없이 화면 전체를 그릴 때 사용
		GLuint m_whiteTexture  = 0; // 그림이 없을 때 쓰는 흰 그림
		GLuint m_seaHeights    = 0; // 높이 0m 그림
		GLuint m_seaNormals    = 0; // 기울기 없는 그림

		struct Grid // 지형 타일에 쓰는 격자
		{
			GLuint  vao          = 0;
			GLuint  vertexBuffer = 0;
			GLuint  indexBuffer  = 0;
			int32_t indexCount   = 0;
		} m_grids[7]; // 한 변 1, 2, 4 ... 64칸

		// 화면 버퍼
		GLuint  m_sceneTarget   = 0; // 장면 (MSAA)
		GLuint  m_sceneColor    = 0;
		GLuint  m_sceneDepth    = 0;
		GLuint  m_resolveTarget = 0; // MSAA를 푼 장면
		GLuint  m_resolveColor  = 0;
		int32_t m_targetWidth   = 0; // 버퍼를 만들 때의 크기와 MSAA
		int32_t m_targetHeight  = 0;
		int32_t m_targetSamples = 0;
		GLuint  m_depthTarget   = 0; // 구석 음영 계산에 쓰는 깊이
		GLuint  m_depthMap      = 0;
		GLuint  m_ambientTarget = 0; // 구석 음영 (가로세로 절반)
		GLuint  m_ambientMap    = 0;
		GLuint  m_shadowTarget  = 0; // 그림자 맵
		GLuint  m_shadowMap     = 0;
		bool    m_isReversedZ   = false; // EXT_clip_control이 있으면 먼 곳까지 정밀한 거꾸로 된 깊이 사용

		// 웹 메르카토르 타일이 없는 위도 85.05도 너머를 덮는 둥근 면
		struct Pole
		{
			GLuint  vao        = 0;
			GLuint  buffers[2] = {};    // 정점, 인덱스
			GLuint  texture    = 0;
			int32_t indexCount = 0;
			std::vector<float> heights; // 격자점의 높이(m)
			glm::dvec3 center{ 0.0 };   // 극점의 월드 좌표
			bool    isVisible  = false; // 이번 프레임에 보이는지
		} m_poles[2]; // 0 북극, 1 남극
		float GetPoleHeight(double longitude, double latitude) const; // 극지방의 높이

		Objects      m_objects;             // 콘텐츠가 올린 물체·선·글자
		HeightReader m_heights;             // 화면과 상관없는 땅 높이
		PickResult   m_selected;            // 고른 건물
		std::vector<BuildingFacts> m_selectedFacts; // 고른 건물의 원본 속성 하나. 아직 읽지 않았으면 비어 있음
		GLuint       m_selectVao       = 0; // 고른 건물 강조용
		GLuint       m_selectBuffer    = 0;
		int32_t      m_selectTriangles = 0; // 면의 정점 수
		int32_t      m_selectLines     = 0; // 선의 정점 수
	};
}
