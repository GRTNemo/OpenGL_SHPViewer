#pragma once
#include <functional>
#include <vector>
#include "World/Objects.h"
#include "World/Sunlight.h"
#include "World/WorldScene.h"

// 지도를 눌러 재는 도구: 거리와 높이 차, 하루 동안 해가 드는 시간
class MeasureTool
{
public:
	enum class Kind { None, Distance, Sunlight };
	std::function<void(const CString&)> m_onResult; // 잰 결과 글. 도구가 끝나면 빈 글

	explicit MeasureTool(World::WorldScene& scene) : m_scene(scene) {}
	void Start(Kind kind);                       // None이면 끝내고 지도에 그린 것을 지움
	Kind GetCurrent() const { return m_kind; }
	bool OnClick(const World::PickResult& pick); // 도구가 사용했으면 true
	void OnDateChanged() { if (m_hasSunPoint) ShowSunlight(); }
	void OnBuildingsChanged();                   // 건물을 숨기거나 다시 보였을 때

private:
	World::WorldScene&      m_scene;               // 결과를 그릴 3D 지도
	Kind                    m_kind = Kind::None;   // 지금 쓰는 도구
	std::vector<int32_t>    m_items;               // 지도에 그린 것
	std::vector<glm::dvec3> m_points;              // 거리를 재는 점들 (경도, 위도, 높이)
	World::Sunlight         m_sunlight;            // 일조 계산
	bool                    m_hasSunPoint = false; // 일조를 잴 지점을 눌렀는지
	double                  m_skyRadius   = 100.0; // 해가 지나는 길을 그릴 거리(m)

	void Clear();        // 지도에 그린 것을 지움
	void ShowDistance(); // 점 사이 거리를 지도와 글로 보임
	void ShowSunlight(); // 해가 지나는 길과 일조 시간을 지도와 글로 보임
	template <class T> void Draw(const T& item) { m_items.push_back(m_scene.GetItems().Add(item)); }
};
