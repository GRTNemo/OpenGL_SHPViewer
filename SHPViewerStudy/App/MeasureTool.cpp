#include "pch.h"
#include "framework.h"
#include "MeasureTool.h"
#include "Content/Content.h"
#include "Geo/GeoProjection.h"
#include "World/TileLoader.h"

// 이 도구가 지도에 그린 것을 모두 지움
void MeasureTool::Clear()
{
	for (int32_t id : m_items) m_scene.GetItems().Remove(id);
	m_items.clear();
}

// 도구를 바꾸고 사용법을 안내
void MeasureTool::Start(Kind kind)
{
	if (kind == Kind::None && m_kind == Kind::None) return;
	Clear();
	m_points.clear();
	m_hasSunPoint = false;
	m_kind        = kind;

	if (!m_onResult) return;
	if (kind == Kind::None)     m_onResult(_T(""));
	if (kind == Kind::Distance) m_onResult(_T("[거리 재기]\n\n지도에서 잴 곳을 차례로 누르세요.\n땅과 건물 모두 됩니다.\n\nEsc: 끝내기"));
	if (kind == Kind::Sunlight)
		m_onResult(_T("[일조 시간]\n\n해가 얼마나 드는지 알고 싶은 땅이나 벽, 지붕을 누르세요.\n날짜를 바꾸면 다시 계산합니다.\n\nEsc: 끝내기"));
}

// 누른 곳을 거리 점으로 더하거나 일조를 잴 지점으로 삼음
bool MeasureTool::OnClick(const World::PickResult& picked)
{
	if (m_kind == Kind::None) return false;
	if (!picked.isHit) return true;

	World::PickResult pick = picked;
	if (!pick.isBuilding && std::abs(pick.lonLat.y) < 85.05) // 멀리서 보면 화면의 땅이 거칠어 높이가 다르므로 가장 자세한 지형으로 바꿈
		pick.lonLat.z = m_scene.GetHeights().GetHeight(pick.lonLat.x, pick.lonLat.y);

	// 거리 재기
	if (m_kind == Kind::Distance) {
		m_points.push_back(pick.lonLat);
		ShowDistance();
		return true;
	}

	// 일조 시간
	const World::WorldFrame&  frame    = m_scene.GetFrame();
	const World::WorldCamera& camera   = m_scene.GetCamera();
	const glm::dvec3          toCamera = camera.m_eye - frame.ToWorld(pick.lonLat);
	m_skyRadius = std::clamp(glm::length(toCamera) * 0.3, 30.0, 3000.0);
	CWaitCursor wait;
	m_sunlight.SetPoint(m_scene.GetTileFile(),
		frame.ToLonLat(frame.ToWorld(pick.lonLat) + glm::normalize(toCamera) * 0.3), m_scene.GetStyles(), !m_scene.GetSettings().isShowRelief); // 누른 면에 묻히지 않게 조금 띄움
	m_hasSunPoint = true;
	ShowSunlight();
	return true;
}

// 건물 숨김이 바뀌면 같은 지점의 일조를 다시 계산
void MeasureTool::OnBuildingsChanged()
{
	if (!m_hasSunPoint) return;
	m_sunlight.SetPoint(m_scene.GetTileFile(), glm::dvec3(m_sunlight.GetPoint()), m_scene.GetStyles(), !m_scene.GetSettings().isShowRelief);
	ShowSunlight();
}

// 누른 점들을 잇는 선과 번호를 그리고, 구간별 거리와 합계를 글로 보냄
void MeasureTool::ShowDistance()
{
	Clear();
	const glm::vec4 color(1.0f, 0.35f, 0.1f, 1.0f);
	World::Line line;
	line.points          = m_points;
	line.isOnGround      = false;
	line.isAlwaysVisible = true;
	line.color           = color;
	if (m_points.size() > 1) Draw(line);

	// 1km부터는 km로 적음
	auto formatDistance = [](double meters) {
		CString text;
		if (std::abs(meters) < 1000.0) text.Format(_T("%.1f m"), meters);
		else                           text.Format(_T("%.3f km"), meters / 1000.0);
		return text;
	};

	// 점마다 번호를 붙이고 앞 점과의 거리를 더함
	CString text(_T("[거리 재기]\n\n"));
	double flatSum     = 0.0; // 수평 거리 합 (m)
	double straightSum = 0.0; // 직선 거리 합 (m)
	for (size_t i = 0; i < m_points.size(); i++) {
		World::Label label;
		label.lonLat = m_points[i];
		label.size   = 18.0f;
		label.color  = glm::vec4(1.0f, 0.85f, 0.75f, 1.0f);
		label.text   = std::to_wstring(i + 1);
		if (i > 0) {
			const glm::dvec3 previousPoint = m_points[i - 1];
			const glm::dvec3 currentPoint  = m_points[i];
			const double flat     = ContentHost::GetDistance(glm::dvec2(previousPoint), glm::dvec2(currentPoint));
			const double straight = glm::length(Geo::LonLatToEcef(currentPoint) - Geo::LonLatToEcef(previousPoint)); // 평면 지도의 늘어남과 상관없는 실제 길이
			flatSum     += flat;
			straightSum += straight;
			text.AppendFormat(_T("%d → %d\n  수평 거리 %s\n  직선 거리 %s\n  높이 차 %+.1f m\n"), static_cast<int32_t>(i), static_cast<int32_t>(i + 1),
				formatDistance(flat).GetString(), formatDistance(straight).GetString(), currentPoint.z - previousPoint.z);
			label.text += L"  " + std::wstring(formatDistance(flatSum));
		}
		Draw(label);
	}

	// 합계와 안내
	if (m_points.size() > 2)
		text.AppendFormat(_T("\n모두 더하면\n  수평 거리 %s\n  직선 거리 %s\n"), formatDistance(flatSum).GetString(), formatDistance(straightSum).GetString());
	if (m_points.size() == 1) text.AppendFormat(_T("시작점 높이 %.1f m\n다음 곳을 누르세요.\n"), m_points[0].z);
	text += _T("\nEsc: 끝내기");
	if (m_onResult) m_onResult(text);
}

// 해가 지나는 길을 하늘에 그리고, 해가 드는 시간을 글로 보냄
void MeasureTool::ShowSunlight()
{
	Clear();
	using State = World::SunlightResult::State;
	const int32_t               day    = m_scene.GetSettings().dayOfYear;
	const World::SunlightResult result = m_sunlight.Measure(m_scene.GetHeights(), day);
	const glm::dvec3            point  = m_sunlight.GetPoint();
	const double meters = Geo::kSemiMajor * Geo::kDegToRad; // 위도 1도의 길이 (m)
	const double cosLat = std::cos(point.y * Geo::kDegToRad);

	// 그 시각의 해를 m_skyRadius만큼 떨어진 곳의 경도, 위도, 높이로
	auto getSkyPosition = [&](double hour) {
		glm::dvec3 sun = World::GetSunDirection(point.x, point.y, hour, day) * m_skyRadius;
		return point + glm::dvec3(sun.x / (meters * cosLat), sun.y / meters, sun.z);
	};

	// 시각을 시:분으로. 전날과 다음 날로 넘어가도 0~24시로 맞춤
	auto formatClock = [](double hour) {
		CString text;
		const int32_t minutes = (static_cast<int32_t>(std::lround(hour * 60.0)) + 2880) % 1440;
		text.Format(_T("%02d:%02d"), minutes / 60, minutes % 60);
		return text;
	};

	// 하늘에서 해가 지나는 길: 비치면 노랑, 가리면 남색, 추정한 건물에 가리면 보라, 산에 가리면 짙은 녹색
	const LPCTSTR   names[]  = { _T("비침"), _T("추정 높이 건물에 가림"), _T("건물에 가림"), _T("산에 가림") };
	const glm::vec4 colors[] = { { 1.0f, 0.75f, 0.0f, 1.0f }, { 0.65f, 0.35f, 0.75f, 1.0f }, { 0.15f, 0.2f, 0.45f, 1.0f }, { 0.25f, 0.4f, 0.25f, 1.0f } };
	CString list;              // 시간대별 상태를 적은 글
	bool hasEstimated = false; // 높이를 추정한 건물에 가린 때가 있는지
	for (const World::SunlightResult::Span& span : result.spans) {
		World::Line line;
		line.isOnGround      = false;
		line.isAlwaysVisible = true;
		line.width           = 6.0f;
		line.color           = colors[static_cast<int>(span.state)];
		const int32_t count = (std::max)(1, static_cast<int32_t>((span.to - span.from) / 0.25)); // 15분마다 꺾음
		for (int32_t i = 0; i <= count; i++) line.points.push_back(getSkyPosition(span.from + (span.to - span.from) * i / count));
		Draw(line);
		hasEstimated |= span.state == State::Estimated;
		list.AppendFormat(_T("%s ~ %s  %s\n"), formatClock(span.from).GetString(), formatClock(span.to).GetString(), names[static_cast<int>(span.state)]);
	}

	// 해가 떠 있는 동안 3시간마다 시각 표시
	for (int32_t hour = 0; hour < 24; hour += 3) {
		if (World::GetSunDirection(point.x, point.y, hour, day).z <= 0.0) continue;
		World::Label label;
		label.text   = std::to_wstring(hour) + L"시";
		label.lonLat = getSkyPosition(hour);
		label.size   = 16.0f;
		label.color  = glm::vec4(1.0f, 0.95f, 0.8f, 1.0f);
		Draw(label);
	}

	// 잰 지점에 해 드는 시간 표시
	auto formatDuration = [](double hours) {
		CString text;
		const int32_t minutes = static_cast<int32_t>(std::lround(hours * 60.0));
		text.Format(_T("%d시간 %02d분"), minutes / 60, minutes % 60);
		return text;
	};
	World::Label label;
	label.text   = L"해 드는 시간 " + std::wstring(formatDuration(result.GetHours(-24.0, 48.0))) + (hasEstimated ? L" (추정)" : L"");
	label.lonLat = point;
	label.size   = 20.0f;
	label.color  = glm::vec4(1.0f, 0.9f, 0.45f, 1.0f);
	Draw(label);

	// 결과 글
	CString text;
	text.Format(_T("[일조 시간]%s\n\n하루 합계 %s\n가장 긴 연속 %s\n"), hasEstimated ? _T(" 추정") : _T(""),
		formatDuration(result.GetHours(-24.0, 48.0)).GetString(), formatDuration(result.GetLongest(-24.0, 48.0)).GetString());
	const bool isKorea = World::IsBuildingArea(glm::dvec2(point)); // 건물 자료가 있는 곳인지
	if (isKorea)
		text.AppendFormat(_T("8~16시 합계 %s\n9~15시 연속 %s\n"),
			formatDuration(result.GetHours(8.0, 16.0)).GetString(), formatDuration(result.GetLongest(9.0, 15.0)).GetString());
	else text += _T("건물 자료가 없는 곳이라 지형만 계산했습니다. 시각은 한국 시각입니다.\n");
	if (hasEstimated)
		text.AppendFormat(_T("\n높이를 추정한 건물이 해를 가립니다. 그 건물이 없다면 합계는 %s입니다.\n"),
			formatDuration(result.GetHours(-24.0, 48.0, true)).GetString());
	text += _T("\n") + list
		+ _T("\n맑은 날 5분 간격으로 계산. 둘레 2km 건물과 10km 지형을 사용. 하나씩 숨긴 건물은 없는 것으로 봄\n\nEsc: 끝내기");
	if (m_onResult) m_onResult(text);
}
