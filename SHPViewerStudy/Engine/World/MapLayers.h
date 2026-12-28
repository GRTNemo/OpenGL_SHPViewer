#pragma once
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include "World/WorldFrame.h"

// 지도 위에 겹쳐 그리는 레이어의 목록. 지도 설정(WorldSettings) 안에 값으로 들어 있어, 콘텐츠가 바꾸거나 더한 레이어도 끝나면 전 상태로 돌아간다
namespace World
{
	// 지도 그림을 주는 곳. 한 번 등록하면 바뀌지 않으므로 여러 스레드가 함께 읽는다
	struct ImageSource
	{
		struct Coverage // 그림이 있는 줌과 범위
		{
			int32_t    minZoom, maxZoom;
			glm::dvec4 area; // 서, 남, 동, 북
		};
		std::string  id;                  // 바뀌지 않는 이름
		std::wstring name;                // 화면에 보이는 이름
		std::wstring server;              // 서버 주소 (https). 비어 있으면 전 세계 타일 파일에서 읽음
		std::wstring path;                // 서버 안 경로. {z} {x} {y}는 타일 번호, {key}는 브이월드 인증키로 바뀜
		std::wstring credit;              // 화면에 적을 자료 출처
		std::vector<Coverage> coverages;
		bool         isTransparent = false; // 비치는 그림인지. false면 아래 그림을 모두 가림

		bool HasTile(const TileKey& key) const; // 그 타일의 그림이 있을 만한지
		bool IsFile() const { return server.empty(); }
		bool IsWorldwide() const { return !coverages.empty() && coverages[0].area.z - coverages[0].area.x >= 360.0; }
	};
	constexpr int32_t kMaxImageSources = 32;            // 등록할 수 있는 수 (TileKey::GetId에서 번호가 차지하는 자리)
	int32_t AddImageSource(const ImageSource& source);  // 등록하고 번호(TileKey.layer)를 돌려줌. 같은 것이 있으면 그 번호, 가득 찼으면 -1
	const ImageSource* GetImageSource(int32_t number);  // 없는 번호면 nullptr
	bool ReadImageSource(const std::wstring& text, ImageSource& source); // "이름|주소|최소 줌|최대 줌|출처|비침"을 풀기. 잘못 적었거나 포트가 있으면 false

	enum class LayerKind { Image, Building }; // 지도 그림, 건물

	struct MapLayer
	{
		std::string  id;                       // 코드에서 찾을 때 쓰는 바뀌지 않는 이름
		std::wstring name;                     // 화면에 보이는 이름
		LayerKind    kind    = LayerKind::Image;
		bool         isShown = true;
		float        opacity = 1.0f;           // 0 안 보임 ~ 1 불투명 (지도 그림만)
		int32_t      source  = -1;             // 지도 그림을 주는 곳의 번호
		std::string  group;                    // Choose로 하나만 고르는 레이어끼리 같은 이름
	};

	class MapLayers
	{
	public:
		static MapLayers MakeDefault(); // 전 세계 사진, 브이월드 지도, 건물
		const std::vector<MapLayer>& GetAll() const { return m_layers; } // 아래에 깔리는 것부터
		const MapLayer* Find(const std::string& id) const;
		bool IsShown(const std::string& id) const { const MapLayer* layer = Find(id); return layer && layer->isShown; }
		bool IsKindShown(LayerKind kind) const; // 그 종류의 레이어가 하나라도 켜져 있는지

		// 바꾸는 함수들. 그런 레이어가 없으면 false
		bool Show(const std::string& id, bool isShown);
		void ShowKind(LayerKind kind, bool isShown);     // 그 종류를 모두 켜거나 끔
		bool Choose(const std::string& id);              // 켜고, 같은 group의 다른 레이어는 끔
		void ShowOnlyImages(const std::vector<std::string>& ids); // 지도 그림은 적은 것만 불투명하게 켬. 뒤에 적은 것이 위
		bool SetOpacity(const std::string& id, float opacity);
		bool Move(const std::string& id, int32_t steps); // 양수면 위로, 음수면 아래로
		bool Remove(const std::string& id);
		bool Add(const MapLayer& layer);                 // 맨 위에 더함. 같은 id가 있으면 그 자리에서 바꿈
		bool AddImage(const ImageSource& source, bool isShown = true); // 지도 그림을 주는 곳을 등록하고 레이어로 더함

	private:
		MapLayer* FindLayer(const std::string& id) { return const_cast<MapLayer*>(Find(id)); }
		std::vector<MapLayer> m_layers; // 아래에 깔리는 것부터
	};
}
