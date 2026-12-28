#include "pch.h"
#include "framework.h"
#include "MeasureTool.h"
#include "Content/Content.h"
#include "Geo/GeoProjection.h"
#include "World/TileLoader.h"

void MeasureTool::Clear()
{
	for (int32_t id : m_items) m_scene.GetItems().Remove(id);
	m_items.clear();
}

void MeasureTool::Start(Kind kind)
{
	if (kind == Kind::None && m_kind == Kind::None) return;
	Clear();
	m_points.clear();
	m_hasSunPoint = false;
	m_kind = kind;
	if (!m_onResult) return;
	if (kind == Kind::None)     m_onResult(_T(""));
	if (kind == Kind::Distance) m_onResult(_T("[거리 재기]\n\n지도에서 잴 곳을 차례로 누르세요.\n땅과 건물 모두 됩니다.\n\nEsc: 끝내기"));
	if (kind == Kind::Sunlight) m_onResult(_T("[일조 시간]\n\n해가 얼마나 드는지 알고 싶은 땅이나 벽, 지붕을 누르세요.\n날짜를 바꾸면 다시 계산합니다.\n\nEsc: 끝내기"));
}

bool MeasureTool::OnClick(const World::PickResult& picked)
{
	if (m_kind == Kind::None) return false;
	if (!picked.isHit) return true;
	World::PickResult pick = picked;
	if (!pick.isBuilding && std::abs(pick.lonLat.y) < 85.05) pick.lonLat.z = m_scene.GetHeights().GetHeight(pick.lonLat.x, pick.lonLat.y); // 멀리서 보면 화면의 땅이 거칠어 높이가 다르므로 가장 자세한 지형으로 바꿈
	if (m_kind == Kind::Distance) { m_points.push_back(pick.lonLat); ShowDistance(); return true; }
	const World::WorldFrame& frame = m_scene.GetFrame();
	const World::WorldCamera& camera = m_scene.GetCamera();
	const glm::dvec3 toCamera = camera.m_eye - frame.ToWorld(pick.lonLat);
	m_skyRadius = std::clamp(glm::length(toCamera) * 0.3, 30.0, 3000.0);
	CWaitCursor wait;
	m_sunlight.SetPoint(m_scene.GetTileFile(), frame.ToLonLat(frame.ToWorld(pick.lonLat) + glm::normalize(toCamera) * 0.3), m_scene.GetStyles()); // 누른 면에 묻히지 않게 조금 띄움
	m_hasSunPoint = true;
	ShowSunlight();
	return true;
}

void MeasureTool::OnBuildingsChanged()
{
	if (!m_hasSunPoint) return;
	m_sunlight.SetPoint(m_scene.GetTileFile(), glm::dvec3(m_sunlight.GetPoint()), m_scene.GetStyles());
	ShowSunlight();
}

void MeasureTool::ShowDistance()
{
	Clear();
	const glm::vec4 color(1.0f, 0.35f, 0.1f, 1.0f);
	World::Line line;
	line.points = m_points; line.isOnGround = false; line.isAlwaysVisible = true; line.color = color;
	if (m_points.size() > 1) Draw(line);
	auto format = [](double meters) { CString text; if (std::abs(meters) < 1000.0) text.Format(_T("%.1f m"), meters); else text.Format(_T("%.3f km"), meters / 1000.0); return text; };
	CString text(_T("[거리 재기]\n\n"));
	double flatSum = 0.0, straightSum = 0.0;
	for (size_t i = 0; i < m_points.size(); i++) {
		World::Label label;
		label.lonLat = m_points[i]; label.size = 18.0f; label.color = glm::vec4(1.0f, 0.85f, 0.75f, 1.0f);
		label.text = std::to_wstring(i + 1);
		if (i > 0) {
			const glm::dvec3 a = m_points[i - 1], b = m_points[i];
			const double flat = ContentHost::GetDistance(glm::dvec2(a), glm::dvec2(b));
			const double straight = glm::length(Geo::LonLatToEcef(b) - Geo::LonLatToEcef(a)); // 평면 지도의 늘어남과 상관없는 실제 길이
			flatSum += flat; straightSum += straight;
			text.AppendFormat(_T("%d → %d\n  수평 거리 %s\n  직선 거리 %s\n  높이 차 %+.1f m\n"), static_cast<int32_t>(i), static_cast<int32_t>(i + 1), format(flat).GetString(), format(straight).GetString(), b.z - a.z);
			label.text += L"  " + std::wstring(format(flatSum));
		}
		Draw(label);
	}
	if (m_points.size() > 2) text.AppendFormat(_T("\n모두 더하면\n  수평 거리 %s\n  직선 거리 %s\n"), format(flatSum).GetString(), format(straightSum).GetString());
	if (m_points.size() == 1) text.AppendFormat(_T("시작점 높이 %.1f m\n다음 곳을 누르세요.\n"), m_points[0].z);
	text += _T("\nEsc: 끝내기");
	if (m_onResult) m_onResult(text);
}

void MeasureTool::ShowSunlight()
{
	Clear();
	using State = World::SunlightResult::State;
	const int32_t day = m_scene.GetSettings().dayOfYear;
	const World::SunlightResult result = m_sunlight.Measure(m_scene.GetHeights(), day);
	const glm::dvec3 point = m_sunlight.GetPoint();
	const double meters = Geo::kSemiMajor * Geo::kDegToRad, cosLat = std::cos(point.y * Geo::kDegToRad);
	auto onSky = [&](double hour) { glm::dvec3 sun = World::GetSunDirection(point.x, point.y, hour, day) * m_skyRadius; return point + glm::dvec3(sun.x / (meters * cosLat), sun.y / meters, sun.z); };

	// 하늘에서 해가 지나는 길: 비치면 노랑, 가리면 남색, 추정한 건물에 가리면 보라
	auto clock = [](double hour) { CString text; const int32_t minutes = (static_cast<int32_t>(std::lround(hour * 60.0)) + 2880) % 1440; text.Format(_T("%02d:%02d"), minutes / 60, minutes % 60); return text; };
	const LPCTSTR names[] = { _T("비침"), _T("추정 높이 건물에 가림"), _T("건물에 가림"), _T("산에 가림") };
	const glm::vec4 colors[] = { { 1.0f, 0.75f, 0.0f, 1.0f }, { 0.65f, 0.35f, 0.75f, 1.0f }, { 0.15f, 0.2f, 0.45f, 1.0f }, { 0.25f, 0.4f, 0.25f, 1.0f } };
	CString list;
	bool hasEstimated = false;
	for (const World::SunlightResult::Span& span : result.spans) {
		World::Line line;
		line.isOnGround = false; line.isAlwaysVisible = true; line.width = 6.0f; line.color = colors[static_cast<int>(span.state)];
		const int32_t count = (std::max)(1, static_cast<int32_t>((span.to - span.from) / 0.25));
		for (int32_t i = 0; i <= count; i++) line.points.push_back(onSky(span.from + (span.to - span.from) * i / count));
		Draw(line);
		hasEstimated |= span.state == State::Estimated;
		list.AppendFormat(_T("%s ~ %s  %s\n"), clock(span.from).GetString(), clock(span.to).GetString(), names[static_cast<int>(span.state)]);
	}
	for (int32_t hour = 0; hour < 24; hour += 3) {
		if (World::GetSunDirection(point.x, point.y, hour, day).z <= 0.0) continue;
		World::Label label;
		label.text = std::to_wstring(hour) + L"시"; label.lonLat = onSky(hour); label.size = 16.0f; label.color = glm::vec4(1.0f, 0.95f, 0.8f, 1.0f);
		Draw(label);
	}
	auto length = [](double hours) { CString text; const int32_t minutes = static_cast<int32_t>(std::lround(hours * 60.0)); text.Format(_T("%d시간 %02d분"), minutes / 60, minutes % 60); return text; };
	World::Label label;
	label.text = L"해 드는 시간 " + std::wstring(length(result.GetHours(-24.0, 48.0))) + (hasEstimated ? L" (추정)" : L"");
	label.lonLat = point; label.size = 20.0f; label.color = glm::vec4(1.0f, 0.9f, 0.45f, 1.0f);
	Draw(label);

	CString text;
	text.Format(_T("[일조 시간]%s\n\n하루 합계 %s\n가장 긴 연속 %s\n"), hasEstimated ? _T(" 추정") : _T(""), length(result.GetHours(-24.0, 48.0)).GetString(), length(result.GetLongest(-24.0, 48.0)).GetString());
	const bool isKorea = World::IsBuildingArea(glm::dvec2(point));
	if (isKorea) text.AppendFormat(_T("8~16시 합계 %s\n9~15시 연속 %s\n"), length(result.GetHours(8.0, 16.0)).GetString(), length(result.GetLongest(9.0, 15.0)).GetString());
	else text += _T("건물 자료가 없는 곳이라 지형만 계산했습니다. 시각은 한국 시각입니다.\n");
	if (hasEstimated) text.AppendFormat(_T("\n높이를 추정한 건물이 해를 가립니다. 그 건물이 없다면 합계는 %s입니다.\n"), length(result.GetHours(-24.0, 48.0, true)).GetString());
	text += _T("\n") + list + _T("\n맑은 날 5분 간격으로 계산. 둘레 2km 건물과 10km 지형을 사용. 하나씩 숨긴 건물은 없는 것으로 봄\n\nEsc: 끝내기");
	if (m_onResult) m_onResult(text);
}
