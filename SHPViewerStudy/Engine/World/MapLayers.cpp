#include <pch.h>
#include "World/MapLayers.h"
#include "World/TileFormat.h"
#include <deque>
#include <mutex>

namespace World
{
	namespace
	{
		// 등록된 지도 그림의 목록. 지우지 않으므로 돌려준 주소는 계속 쓸 수 있음
		struct SourceList
		{
			std::mutex mutex;
			std::deque<ImageSource> sources;
		};
		SourceList& GetSourceList()
		{
			static SourceList list;
			return list;
		}

		// 브이월드 지도 하나. 우리나라 둘레는 넓은 줌, 우리나라는 자세한 줌까지 있음
		ImageSource MakeVWorld(const std::string& id, const std::wstring& name, const std::wstring& layer, const std::wstring& extension)
		{
			ImageSource source;
			source.id        = id;
			source.name      = name;
			source.server    = L"api.vworld.kr";
			source.path      = L"/req/wmts/1.0.0/{key}/" + layer + L"/{z}/{y}/{x}." + extension;
			source.credit    = L"브이월드";
			source.coverages = { { 6, 9, { 112.0, 28.0, 144.0, 47.0 } }, { 10, 19, { 124.0, 32.5, 132.5, 43.2 } } };
			return source;
		}
	}

	// 줌과 범위가 맞는지
	bool ImageSource::HasTile(const TileKey& key) const
	{
		glm::dvec2 southWest = Geo::TileToLonLat({ key.x * 1.0, key.y + 1.0 }, key.z);
		glm::dvec2 northEast = Geo::TileToLonLat({ key.x + 1.0, key.y * 1.0 }, key.z);
		for (const Coverage& coverage : coverages) {
			if (key.z >= coverage.minZoom && key.z <= coverage.maxZoom && northEast.x > coverage.area.x && southWest.x < coverage.area.z
				&& northEast.y > coverage.area.y && southWest.y < coverage.area.w) return true;
		}
		return false;
	}

	int32_t AddImageSource(const ImageSource& source)
	{
		SourceList& list = GetSourceList();
		std::lock_guard<std::mutex> lock(list.mutex);
		auto isSameCoverage = [](const ImageSource::Coverage& left, const ImageSource::Coverage& right) {
			return left.minZoom == right.minZoom && left.maxZoom == right.maxZoom && left.area == right.area;
		};
		for (size_t i = 0; i < list.sources.size(); i++) {
			const ImageSource& other = list.sources[i];
			if (other.id == source.id && other.name == source.name && other.server == source.server && other.path == source.path
				&& other.credit == source.credit && other.isTransparent == source.isTransparent
				&& std::equal(other.coverages.begin(), other.coverages.end(), source.coverages.begin(), source.coverages.end(), isSameCoverage))
				return static_cast<int32_t>(i);
		}
		if (list.sources.size() >= kMaxImageSources) return -1;
		list.sources.push_back(source);
		return static_cast<int32_t>(list.sources.size()) - 1;
	}

	const ImageSource* GetImageSource(int32_t number)
	{
		SourceList& list = GetSourceList();
		std::lock_guard<std::mutex> lock(list.mutex);
		return number >= 0 && number < static_cast<int32_t>(list.sources.size()) ? &list.sources[number] : nullptr;
	}

	// config.ini에 적은 한 줄을 지도 그림으로 바꿈
	bool ReadImageSource(const std::wstring& text, ImageSource& source)
	{
		std::vector<std::wstring> values(1);
		for (wchar_t letter : text) {
			if (letter == L'|') values.emplace_back();
			else values.back() += letter;
		}
		const std::wstring scheme = L"https://";
		if (values.size() < 4 || values[0].empty() || values[1].compare(0, scheme.size(), scheme) != 0) return false;
		const size_t slash = values[1].find(L'/', scheme.size());
		if (slash == std::wstring::npos) return false;
		source.name   = values[0];
		source.server = values[1].substr(scheme.size(), slash - scheme.size());
		source.path   = values[1].substr(slash);
		for (const wchar_t* mark : { L"{z}", L"{x}", L"{y}" }) if (source.path.find(mark) == std::wstring::npos) return false;
		const int32_t minZoom = _wtoi(values[2].c_str()), maxZoom = _wtoi(values[3].c_str());
		if (source.server.empty() || source.server.find(L':') != std::wstring::npos || minZoom < 0 || maxZoom > 19 || minZoom > maxZoom) return false;
		source.coverages     = { { minZoom, maxZoom, { -180.0, -90.0, 180.0, 90.0 } } };
		source.credit        = values.size() > 4 ? values[4] : L"";
		source.isTransparent = values.size() > 5 && values[5] == L"1";
		return true;
	}

	// 처음에 보이는 레이어. 아래에 깔리는 것부터
	MapLayers MapLayers::MakeDefault()
	{
		MapLayers layers;
		ImageSource world;
		world.id        = "world.photo";
		world.name      = L"전 세계 사진";
		world.credit    = L"NASA Blue Marble";
		world.coverages = { { 0, kWorldImageMaxZoom, { -180.0, -90.0, 180.0, 90.0 } } };
		layers.AddImage(world);
		layers.AddImage(MakeVWorld("vworld.base", L"일반 지도", L"Base", L"png"));
		layers.AddImage(MakeVWorld("vworld.white", L"흰 지도", L"white", L"png"), false);
		layers.AddImage(MakeVWorld("vworld.midnight", L"어두운 지도", L"midnight", L"png"), false);
		layers.AddImage(MakeVWorld("vworld.satellite", L"위성 사진", L"Satellite", L"jpeg"), false);
		for (MapLayer& layer : layers.m_layers) if (layer.id != world.id) layer.group = "base";
		ImageSource hybrid = MakeVWorld("vworld.hybrid", L"지명과 도로", L"Hybrid", L"png");
		hybrid.isTransparent = true;
		layers.AddImage(hybrid, false);

		MapLayer building;
		building.id   = "korea.building";
		building.name = L"건물";
		building.kind = LayerKind::Building;
		layers.Add(building);
		return layers;
	}

	const MapLayer* MapLayers::Find(const std::string& id) const
	{
		for (const MapLayer& layer : m_layers) if (layer.id == id) return &layer;
		return nullptr;
	}

	bool MapLayers::IsKindShown(LayerKind kind) const
	{
		return std::any_of(m_layers.begin(), m_layers.end(), [kind](const MapLayer& layer) { return layer.kind == kind && layer.isShown; });
	}

	bool MapLayers::Show(const std::string& id, bool isShown)
	{
		MapLayer* layer = FindLayer(id);
		if (layer) layer->isShown = isShown;
		return layer != nullptr;
	}

	void MapLayers::ShowKind(LayerKind kind, bool isShown)
	{
		for (MapLayer& layer : m_layers) if (layer.kind == kind) layer.isShown = isShown;
	}

	bool MapLayers::Choose(const std::string& id)
	{
		const MapLayer* chosen = Find(id);
		if (!chosen) return false;
		const std::string group = chosen->group;
		for (MapLayer& layer : m_layers) if (!group.empty() && layer.group == group) layer.isShown = false;
		return Show(id, true);
	}

	void MapLayers::ShowOnlyImages(const std::vector<std::string>& ids)
	{
		ShowKind(LayerKind::Image, false);
		for (const std::string& id : ids) {
			Show(id, true);
			SetOpacity(id, 1.0f);
			Move(id, static_cast<int32_t>(m_layers.size()));
		}
	}

	bool MapLayers::SetOpacity(const std::string& id, float opacity)
	{
		MapLayer* layer = FindLayer(id);
		if (layer) layer->opacity = std::clamp(opacity, 0.0f, 1.0f);
		return layer != nullptr;
	}

	bool MapLayers::Move(const std::string& id, int32_t steps)
	{
		const MapLayer* found = Find(id);
		if (!found) return false;
		int32_t       from = static_cast<int32_t>(found - m_layers.data());
		const int32_t to   = std::clamp(from + steps, 0, static_cast<int32_t>(m_layers.size()) - 1);
		for (; from < to; from++) std::swap(m_layers[from], m_layers[from + 1]);
		for (; from > to; from--) std::swap(m_layers[from], m_layers[from - 1]);
		return true;
	}

	bool MapLayers::Remove(const std::string& id)
	{
		return std::erase_if(m_layers, [&id](const MapLayer& layer) { return layer.id == id; }) > 0;
	}

	// 지도 그림이면 번호가 있어야 더함
	bool MapLayers::Add(const MapLayer& layer)
	{
		if (layer.id.empty() || (layer.kind == LayerKind::Image && !GetImageSource(layer.source))) return false;
		if (MapLayer* same = FindLayer(layer.id)) *same = layer;
		else m_layers.push_back(layer);
		return true;
	}

	bool MapLayers::AddImage(const ImageSource& source, bool isShown)
	{
		MapLayer layer;
		layer.id      = source.id;
		layer.name    = source.name;
		layer.isShown = isShown;
		layer.source  = AddImageSource(source);
		return Add(layer);
	}
}
