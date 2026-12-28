#include <pch.h>
#include "Content/Content.h"
#include "WorldMode.h"

std::vector<ContentInfo>& GetContentList() { static std::vector<ContentInfo> list; return list; }

RegisterContent::RegisterContent(const wchar_t* name, const wchar_t* description, std::function<std::unique_ptr<Content>()> make)
{
	std::vector<ContentInfo>& list = GetContentList();
	ContentInfo info{ name, description, std::move(make) };
	list.insert(std::upper_bound(list.begin(), list.end(), info, [](const ContentInfo& a, const ContentInfo& b) { return a.name < b.name; }), std::move(info));
}

World::WorldScene&    ContentHost::GetScene()    { return m_world.GetScene(); }
World::WorldSettings& ContentHost::GetSettings() { return m_world.GetScene().GetSettings(); }
World::Objects&       ContentHost::GetItems()    { return m_world.GetScene().GetItems(); }
World::BuildingStyles& ContentHost::GetStyles() { return m_world.GetScene().GetStyles(); }
float ContentHost::GetGroundHeight(double longitude, double latitude) { return std::abs(latitude) > 85.05 ? GetScene().GetGroundHeight(longitude, latitude) : GetScene().GetHeights().GetHeight(longitude, latitude); }
void ContentHost::SetControl(CameraControl control) { m_following.shapeId = 0; m_world.SetControl(control == CameraControl::Follow ? CameraControl::Free : control); }
void ContentHost::SetMessage(const std::wstring& text) { if (m_onMessage) m_onMessage(text); }
void ContentHost::SetButtons(const std::vector<std::wstring>& names) { if (m_onButtons) m_onButtons(names); }

bool ContentHost::Run(size_t index)
{
	if (m_callDepth > 0) return false; // 콘텐츠 안에서 다른 콘텐츠를 시작할 수 없음
	Stop();
	if (index >= GetContentList().size()) return false;
	const World::WorldCamera& camera = GetScene().GetCamera();
	m_savedPose = { camera.m_longitude, camera.m_latitude, camera.m_height, camera.m_heading, camera.m_tilt };
	m_savedSettings = GetSettings();
	m_savedStyles = GetStyles();
	GetStyles().Restore({});
	SetMessage(GetContentList()[index].description);
	m_content = GetContentList()[index].make();
	Call([this] { m_content->Start(*this); GetScene().ApplySettings(); });
	return IsRunning();
}

// 콘텐츠의 함수를 부름. 그 안에서 Stop을 부르면 함수가 끝난 뒤에 끝냄 (실행 중인 콘텐츠를 지우지 않기 위해)
void ContentHost::Call(const std::function<void()>& work)
{
	m_callDepth++;
	work();
	m_callDepth--;
	if (m_callDepth == 0 && m_isStopRequested) Stop();
}

bool ContentHost::OnClick(const World::PickResult& pick)
{
	bool isUsed = false;
	if (m_content) Call([&] { isUsed = m_content->OnClick(*this, pick); });
	return isUsed;
}

void ContentHost::OnButton(int32_t index) { if (m_content) Call([&] { m_content->OnButton(*this, index); }); }

void ContentHost::Stop()
{
	if (!m_content) return;
	if (m_callDepth > 0) { m_isStopRequested = true; return; }
	m_callDepth++; m_content->Stop(*this); m_callDepth--;
	m_isStopRequested = false;
	m_content.reset();
	m_flight = Flight(); m_following = {};
	m_physics.Stop();
	GetItems().Clear();
	m_world.SetControl(CameraControl::Free);
	bool isGlobe = GetSettings().isGlobe; // 평면·지구 선택은 사용자가 바꾼 대로 둠
	GetSettings() = m_savedSettings;
	GetStyles().Restore(m_savedStyles);
	GetSettings().isGlobe = isGlobe;
	Apply(m_savedPose);
	GetScene().ApplySettings();
	SetButtons({});
	SetMessage(L"");
	if (m_onStop) m_onStop();
}

void ContentHost::Update(double seconds)
{
	if (!m_content) return;
	seconds = (std::min)(seconds, 0.1);
	if (m_flight.isActive) {
		m_flight.elapsed += seconds;
		double t = m_flight.seconds > 0.0 ? (std::min)(m_flight.elapsed / m_flight.seconds, 1.0) : 1.0, s = t * t * (3.0 - 2.0 * t);
		const Pose& a = m_flight.from; const Pose& b = m_flight.to;
		auto mix = [s](double x, double y) { return x + (y - x) * s; };
		Pose pose{ a.longitude + std::remainder(b.longitude - a.longitude, 360.0) * s, mix(a.latitude, b.latitude), std::exp(mix(std::log(a.height + 500.0), std::log(b.height + 500.0))) - 500.0 + m_flight.hop * std::sin(Geo::kPi * s), a.heading + std::remainder(b.heading - a.heading, 360.0) * s, mix(a.tilt, b.tilt) };
		Apply(t < 1.0 ? pose : b);
		if (t >= 1.0) { m_flight.isActive = false; if (auto arrived = std::move(m_flight.onArrive)) Call(arrived); }
	}
	if (!m_content) return;
	m_physics.Update(seconds, GetItems());
	for (const ContactEvent& contact : m_physics.TakeContacts()) { Call([&] { m_content->OnContact(*this, contact); }); if (!m_content) return; }
	Call([&] { m_content->Update(*this, seconds); });
	if (m_content && m_following.shapeId) UpdateFollow(seconds);
}

void ContentHost::OnKey(int32_t key, bool isDown)
{
	if (key < 0 || key >= 256 || m_keys[key] == isDown) return; // 누르고 있을 때 되풀이되는 입력은 버림
	m_keys[key] = isDown;
	if (m_content) Call([&] { m_content->OnKey(*this, key, isDown); });
}

void ContentHost::ReleaseKeys() { for (int32_t key = 0; key < 256; key++) OnKey(key, false); }

glm::dvec2 ContentHost::GetMoveInput() const
{
	auto axis = [this](int32_t plus, int32_t plusArrow, int32_t minus, int32_t minusArrow) { return (IsKeyDown(plus) || IsKeyDown(plusArrow) ? 1.0 : 0.0) - (IsKeyDown(minus) || IsKeyDown(minusArrow) ? 1.0 : 0.0); };
	glm::dvec2 input(axis('D', VK_RIGHT, 'A', VK_LEFT), axis('W', VK_UP, 'S', VK_DOWN));
	return input.x != 0.0 && input.y != 0.0 ? glm::normalize(input) : input;
}

void ContentHost::Follow(int32_t shapeId, double lookHeight, double distance, double heading, double tilt)
{
	m_flight.isActive = false;
	m_world.SetControl(CameraControl::Follow);
	m_world.m_followDistance = distance;
	GetScene().GetCamera().m_heading = heading; GetScene().GetCamera().m_tilt = tilt;
	m_following = {}; m_following.shapeId = shapeId; m_following.lookHeight = lookHeight;
	UpdateFollow(0.0);
}

void ContentHost::UpdateFollow(double seconds)
{
	const World::Shape* shape = GetItems().GetShape(m_following.shapeId);
	if (!shape) { m_following.shapeId = 0; SetControl(CameraControl::Free); return; } // 따라가던 물체를 지움
	const World::WorldCamera& camera = GetScene().GetCamera();
	// 계단이나 턱을 오를 때 화면이 튀지 않게 높이만 조금 늦게 따라감
	double& height = m_following.baseHeight;
	const double wanted = shape->lonLat.z + m_following.lookHeight;
	height = m_following.isFirst || std::abs(wanted - height) > 5.0 ? wanted : height + (wanted - height) * (1.0 - std::exp(-seconds * 14.0));
	const glm::dvec3 target(shape->lonLat.x, shape->lonLat.y, height);
	const double tilt = camera.m_tilt * Geo::kDegToRad, heading = camera.m_heading * Geo::kDegToRad;
	const glm::dvec3 back(-std::sin(heading) * std::sin(tilt), -std::cos(heading) * std::sin(tilt), std::cos(tilt));
	// 벽이나 땅에 가리면 바로 당기고, 트이면 천천히 물러남. 벽에 붙으면 벽 안쪽이 보이므로 0.3m 앞에서 멈춤
	const double distance = m_world.m_followDistance, open = m_physics.Raycast(target, GetOffset(target, back * (distance + 0.3)));
	const double clear = (std::max)(open * (distance + 0.3) - 0.3, 0.3);
	double& seen = m_following.seenDistance;
	seen = m_following.isFirst || clear < seen ? clear : seen + (clear - seen) * (1.0 - std::exp(-seconds * 5.0));
	m_following.isFirst = false;
	const glm::dvec3 eye = GetOffset(target, back * seen);
	Apply({ eye.x, eye.y, eye.z, camera.m_heading, camera.m_tilt });
}

void ContentHost::Apply(const Pose& pose)
{
	World::WorldCamera& camera = GetScene().GetCamera();
	camera.m_longitude = pose.longitude; camera.m_latitude = pose.latitude; camera.m_height = pose.height; camera.m_heading = pose.heading; camera.m_tilt = pose.tilt;
	camera.Update(GetScene().GetFrame());
	GetScene().ReDraw();
}

void ContentHost::SetArea(double west, double south, double east, double north, int32_t maxZoom)
{
	// 지형과 건물이 같은 곳에서 끝나도록 가장 넓은 건물 타일의 경계까지 넓힘
	const int32_t zoom = World::kBuildingMinZoom;
	glm::dvec2 low = glm::floor(Geo::LonLatToTile({ west, north }, zoom)), high = glm::ceil(Geo::LonLatToTile({ east, south }, zoom));
	glm::dvec2 northWest = Geo::TileToLonLat(low, zoom), southEast = Geo::TileToLonLat(high, zoom);
	GetSettings().area = { northWest.x + 1e-7, southEast.y + 1e-7, southEast.x - 1e-7, northWest.y - 1e-7 };
	GetSettings().maxZoom = maxZoom;
	GetScene().ApplySettings();
}

void ContentHost::SetCamera(double longitude, double latitude, double height, double heading, double tilt)
{
	m_flight.isActive = false;
	Apply({ longitude, latitude, height, heading, tilt });
}

void ContentHost::FlyTo(double longitude, double latitude, double height, double heading, double tilt, double seconds, std::function<void()> onArrive)
{
	const World::WorldCamera& camera = GetScene().GetCamera();
	const glm::dvec4& area = GetSettings().area;
	if (camera.m_longitude < area.x || camera.m_longitude > area.z || camera.m_latitude < area.y || camera.m_latitude > area.w) seconds = 0.0; // 읽지 않는 곳에서 출발하면 보여 줄 것이 없으므로 바로 옮김
	m_flight.from = { camera.m_longitude, camera.m_latitude, camera.m_height, camera.m_heading, camera.m_tilt };
	m_flight.to   = { longitude, latitude, height, heading, tilt };
	m_flight.seconds = seconds; m_flight.elapsed = 0.0; m_flight.isActive = true;
	m_flight.hop = (std::max)(0.0, GetDistance({ camera.m_longitude, camera.m_latitude }, { longitude, latitude }) * 0.4 - (std::max)(camera.m_height, height)); // 멀리 갈 때는 높이 올라갔다 내려옴
	m_flight.onArrive = std::move(onArrive);
	if (seconds <= 0.0) { m_flight.isActive = false; Apply(m_flight.to); if (auto arrived = std::move(m_flight.onArrive)) Call(arrived); }
}

void ContentHost::FlyAround(double longitude, double latitude, double distance, double heading, double tilt, double seconds, std::function<void()> onArrive)
{
	glm::dvec2 eye = MoveTo({ longitude, latitude }, heading + 180.0, distance * std::sin(tilt * Geo::kDegToRad));
	FlyTo(eye.x, eye.y, GetGroundHeight(longitude, latitude) + distance * std::cos(tilt * Geo::kDegToRad), heading, tilt, seconds, std::move(onArrive));
}

// 방위: 출발점에서 도착점을 잇는 직선을 그 자리의 동·북 방향으로 나누어 계산
static glm::dvec3 GetLocalDirection(const glm::dvec2& from, const glm::dvec2& to)
{
	World::WorldFrame globe; globe.m_isGlobe = true;
	return glm::transpose(globe.GetAxes({ from, 0.0 })) * (globe.ToWorld({ to, 0.0 }) - globe.ToWorld({ from, 0.0 }));
}

glm::dvec3 ContentHost::GetOffset(const glm::dvec3& from, const glm::dvec3& eastNorthUp)
{
	World::WorldFrame globe; globe.m_isGlobe = true;
	return globe.ToLonLat(globe.ToWorld(from) + globe.GetAxes(from) * eastNorthUp);
}

double ContentHost::GetAzimuth(const glm::dvec2& from, const glm::dvec2& to)
{
	glm::dvec3 d = GetLocalDirection(from, to);
	return std::fmod(std::atan2(d.x, d.y) * Geo::kRadToDeg + 360.0, 360.0);
}

double ContentHost::GetDistance(const glm::dvec2& from, const glm::dvec2& to)
{
	// 두 점 사이 타원체의 휘어진 정도를 반지름으로 하는 원호의 길이
	double latitude = (from.y + to.y) * 0.5 * Geo::kDegToRad, azimuth = GetAzimuth(from, to) * Geo::kDegToRad, e2 = Geo::kFlattening * (2.0 - Geo::kFlattening);
	double n = Geo::kSemiMajor / std::sqrt(1.0 - e2 * std::sin(latitude) * std::sin(latitude)), m = n * (1.0 - e2) / (1.0 - e2 * std::sin(latitude) * std::sin(latitude));
	double radius = 1.0 / (std::cos(azimuth) * std::cos(azimuth) / m + std::sin(azimuth) * std::sin(azimuth) / n);
	return 2.0 * radius * std::asin((std::min)(glm::length(GetLocalDirection(from, to)) / (2.0 * radius), 1.0));
}

glm::dvec2 ContentHost::MoveTo(const glm::dvec2& from, double azimuth, double distance)
{
	World::WorldFrame globe; globe.m_isGlobe = true;
	const double angle = distance / 6371000.0, a = azimuth * Geo::kDegToRad;
	glm::dvec3 local(std::sin(a) * std::sin(angle), std::cos(a) * std::sin(angle), std::cos(angle) - 1.0);
	glm::dvec2 to(globe.ToLonLat(globe.ToWorld({ from, 0.0 }) + globe.GetAxes({ from, 0.0 }) * (local * 6371000.0)));
	for (int32_t i = 0; i < 3; i++) { // 구로 어림한 거리를 타원체 거리에 맞춤
		double error = distance / (std::max)(GetDistance(from, to), 1e-6);
		if (std::abs(error - 1.0) < 1e-9) break;
		to = from + glm::dvec2(std::remainder(to.x - from.x, 360.0), to.y - from.y) * error;
		to.x = std::remainder(to.x, 360.0);
	}
	return to;
}

std::vector<glm::dvec3> ContentHost::GetPath(const glm::dvec2& from, double azimuth, double distance, double height, int32_t count)
{
	std::vector<glm::dvec3> points{ { from, height } };
	for (int32_t i = 1; i <= count; i++) points.push_back({ MoveTo(from, azimuth, distance * i / count), height });
	return points;
}

std::string ContentHost::TestWalk(double longitude, double latitude, double limit)
{
	const World::Shape* shape = m_following.shapeId ? GetItems().GetShape(m_following.shapeId) : nullptr;
	if (!shape) return "walk: 따라가는 물체가 없음";
	const glm::dvec3 start = shape->lonLat;
	double seconds = 0.0, slowest = 0.0;
	OnKey('W', true);
	while (seconds < limit && m_following.shapeId) {
		shape = GetItems().GetShape(m_following.shapeId);
		if (!shape || GetDistance(glm::dvec2(shape->lonLat), { longitude, latitude }) < 0.5) break;
		GetScene().GetCamera().m_heading = GetAzimuth(glm::dvec2(shape->lonLat), { longitude, latitude });
		Update(1.0 / 60.0);
		slowest = (std::max)(slowest, m_physics.m_lastMilliseconds);
		seconds += 1.0 / 60.0;
	}
	OnKey('W', false);
	shape = m_following.shapeId ? GetItems().GetShape(m_following.shapeId) : nullptr;
	if (!shape) return "walk: 끝남";
	char text[256];
	snprintf(text, sizeof(text), "walk: %.2f초 동안 %.2f m, 남은 거리 %.2f m, 머리 높이 %.2f -> %.2f m, 물리 최대 %.2f ms", seconds, GetDistance(glm::dvec2(start), glm::dvec2(shape->lonLat)), GetDistance(glm::dvec2(shape->lonLat), { longitude, latitude }), start.z, shape->lonLat.z, slowest);
	return text;
}
