#include <pch.h>
#include "Content/Content.h"
#include "WorldMode.h"

// 등록된 콘텐츠 목록. 다른 .cpp의 전역 변수가 먼저 부를 수 있으므로 처음 부를 때 만듦
std::vector<ContentInfo>& GetContentList()
{
	static std::vector<ContentInfo> list;
	return list;
}

// 이름 순서에 맞는 자리에 콘텐츠를 넣음
RegisterContent::RegisterContent(const char* id, const wchar_t* name, const wchar_t* description, std::function<std::unique_ptr<Content>()> make,
	std::vector<ContentOption> options)
{
	std::vector<ContentInfo>& list = GetContentList();
	ContentInfo info{ id, name, description, std::move(make), std::move(options) };
	list.insert(std::upper_bound(list.begin(), list.end(), info,
		[](const ContentInfo& left, const ContentInfo& right) { return left.name < right.name; }), std::move(info));
}

int32_t FindContent(const std::string& id)
{
	const std::vector<ContentInfo>& list = GetContentList();
	for (size_t i = 0; i < list.size(); i++) if (list[i].id == id) return static_cast<int32_t>(i);
	return -1;
}

int32_t ContentHost::GetOption(const std::string& id) const
{
	for (const ContentOption& option : m_options) if (option.id == id) return option.choice;
	World::Log("content: 없는 설정: " + id);
	return 0;
}

World::WorldScene&     ContentHost::GetScene()    { return m_world.GetScene(); }
World::WorldSettings&  ContentHost::GetSettings() { return m_world.GetScene().GetSettings(); }
World::Objects&        ContentHost::GetItems()    { return m_world.GetScene().GetItems(); }
World::BuildingStyles& ContentHost::GetStyles()   { return m_world.GetScene().GetStyles(); }

// 땅 높이 (해발 m). 지도 타일이 없는 극지방은 장면에 물어봄
float ContentHost::GetGroundHeight(double longitude, double latitude)
{
	return std::abs(latitude) > 85.05 ? GetScene().GetGroundHeight(longitude, latitude) : GetScene().GetHeights().GetHeight(longitude, latitude);
}

// 카메라 조작 방법을 바꿈. 따라다니던 것은 끝냄
void ContentHost::SetControl(CameraControl control)
{
	if (m_following.shapeId) GetSettings().minClearance = m_savedClearance;
	m_following.shapeId = 0;
	m_world.SetControl(control == CameraControl::Follow ? CameraControl::Free : control);
}

// 카메라를 다른 곳으로 옮길 때 따라가던 것을 끝냄
void ContentHost::EndFollow()
{
	if (m_following.shapeId) SetControl(CameraControl::Free);
}

// 콘텐츠의 함수 밖에서 평면·지구가 바뀌었으면 사용자가 바꾼 것이므로, 콘텐츠를 끝낸 뒤에도 그대로 둠
void ContentHost::CheckGlobe()
{
	if (GetSettings().isGlobe == m_isGlobe) return;
	m_isGlobe = m_savedSettings.isGlobe = GetSettings().isGlobe;
}

// 왼쪽 패널의 글을 바꿈
void ContentHost::SetMessage(const std::wstring& text)
{
	if (m_onMessage) m_onMessage(text);
}

// 왼쪽 패널의 단추를 바꿈
void ContentHost::SetButtons(const std::vector<std::wstring>& names)
{
	if (m_onButtons) m_onButtons(names);
}

// work를 실행하고, 오류가 나면 기록한 뒤 이유를 돌려줌. 오류가 없으면 빈 글
static std::wstring Try(const std::function<void()>& work)
{
	std::wstring error;
	try { work(); return error; }
	catch (const std::exception& exception) { error = CA2W(exception.what()); }
	catch (...) {}
	if (error.empty()) error = L"알 수 없는 오류";
	World::Log("content: 오류: " + std::string(CW2A(error.c_str())));
	return error;
}

// 지금 설정과 카메라를 기억해 두고 콘텐츠를 시작
bool ContentHost::Run(size_t index, const std::vector<int32_t>& choices)
{
	if (m_callDepth > 0) return false; // 콘텐츠 안에서 다른 콘텐츠를 시작할 수 없음
	Stop();
	if (index >= GetContentList().size()) return false;

	// 만들지 못하면 바꾼 것이 없는 채로 그만둠
	std::unique_ptr<Content> content;
	std::wstring error = Try([&] { content = GetContentList()[index].make(); });
	if (!error.empty()) { SetMessage(L"콘텐츠를 시작하지 못했습니다.\n" + error); return false; }

	// 고른 설정
	m_options = GetContentList()[index].options;
	for (size_t i = 0; i < (std::min)(choices.size(), m_options.size()); i++)
		if (choices[i] >= 0 && choices[i] < static_cast<int32_t>(m_options[i].choices.size())) m_options[i].choice = choices[i];

	// 끝날 때 되돌릴 것을 저장
	const World::WorldCamera& camera = GetScene().GetCamera();
	m_savedPose     = { camera.m_longitude, camera.m_latitude, camera.m_height, camera.m_heading, camera.m_tilt };
	m_savedFovY     = camera.m_fovY;
	m_savedSettings = GetSettings();
	m_wasGlobe      = m_isGlobe = GetSettings().isGlobe;
	m_savedStyles   = GetStyles();
	GetStyles().Restore({});
	GetScene().Select({});

	// 시작
	SetMessage(GetContentList()[index].description);
	m_content = std::move(content);
	Call([this] {
		m_content->Start(*this);
		GetScene().ApplySettings();
	});
	return IsRunning();
}

// 콘텐츠의 함수를 부름. 그 안에서 Stop을 부르면 함수가 끝난 뒤에 끝냄 (실행 중인 콘텐츠를 지우지 않기 위해)
void ContentHost::Call(const std::function<void()>& work)
{
	if (m_callDepth == 0) CheckGlobe();
	m_callDepth++;
	const std::wstring error = Try(work);
	m_callDepth--;

	// 오류가 난 콘텐츠는 상태를 믿을 수 없으므로 끝냄. 뷰어는 계속 씀
	if (!error.empty()) {
		m_isStopRequested = true;
		m_stopReason      = L"콘텐츠에 오류가 나서 끝냈습니다.\n" + error;
	}
	if (m_callDepth > 0) return;
	m_isGlobe = GetSettings().isGlobe;
	if (m_isStopRequested) Stop(m_stopReason);
}

// 지도를 누른 것을 콘텐츠에 알림. 콘텐츠가 썼으면 true
bool ContentHost::OnClick(const World::PickResult& pick)
{
	bool isUsed = false;
	if (m_content) Call([&] { isUsed = m_content->OnClick(*this, pick); });
	return isUsed;
}

// 마우스 상태를 기억하고 콘텐츠에 알림. 콘텐츠를 시작하기 전에 누른 버튼을 뗀 것은 알리지 않음
bool ContentHost::OnMouse(const MouseEvent& mouse)
{
	m_mousePosition = mouse.position;
	bool& isDown = m_isMouseDown[mouse.isLeft ? 0 : 1];
	const bool isReleased = mouse.action == MouseAction::Up || mouse.action == MouseAction::Cancel;
	if (isReleased && !isDown) return false;
	if (!m_content) return false;
	if (mouse.action == MouseAction::Down) isDown = true;
	if (isReleased) isDown = false;
	bool isUsed = false;
	Call([&] { isUsed = m_content->OnMouse(*this, mouse); });
	return isUsed;
}

// 화면에 붙인 단추를 누른 것을 콘텐츠에 알림
void ContentHost::OnPanel(int32_t id)
{
	if (m_content) Call([&] { m_content->OnPanel(*this, id); });
}

// 산이나 건물보다 가까이 있는 물체를 찾음
int32_t ContentHost::PickShape(const glm::vec2& position)
{
	const World::PickResult pick = GetScene().Pick(position.x, position.y);
	const World::WorldCamera& camera = GetScene().GetCamera();
	double distance = pick.isHit ? pick.distance : 1.0e9;
	return GetItems().FindShape(GetScene().GetFrame(), camera.m_eye, camera.GetRay(position.x, position.y), distance);
}

// 커서의 광선이 그 높이의 면과 만나는 곳
bool ContentHost::GetPointAt(const glm::vec2& position, double height, glm::dvec3& lonLat)
{
	const World::WorldCamera& camera = GetScene().GetCamera();
	const World::WorldFrame& frame = GetScene().GetFrame();
	const glm::dvec3 ray = camera.GetRay(position.x, position.y);
	const glm::dvec3 up  = frame.GetAxes({ camera.m_longitude, camera.m_latitude, camera.m_height })[2];
	if (camera.m_height <= height && glm::dot(ray, up) <= 0.0) return false; // 면보다 낮은 데서 내려다봄. 지구에서는 반대편과 만나므로 미리 거름
	glm::dvec3 hit;
	if (!World::WorldCamera::HitSurface(frame, camera.m_eye, ray, height, hit)) return false;
	const glm::dvec3 found = frame.ToLonLat(hit);
	if (!std::isfinite(found.x) || !std::isfinite(found.y)) return false; // 지평선에 닿을 듯한 광선
	lonLat = found;
	return true;
}

// 왼쪽 패널의 단추를 누른 것을 콘텐츠에 알림
void ContentHost::OnButton(int32_t index)
{
	if (m_content) Call([&] { m_content->OnButton(*this, index); });
}

// 콘텐츠를 끝내고 지도를 시작하기 전으로 되돌림
void ContentHost::Stop(const std::wstring& reason)
{
	if (!m_content) return;
	if (m_callDepth > 0) { // 콘텐츠의 함수가 끝난 뒤 Call에서 다시 부름
		m_isStopRequested = true;
		m_stopReason      = reason;
		return;
	}
	CheckGlobe();

	// 콘텐츠에 알린 뒤 없앰. 이미 끝내는 중이므로 여기서 난 오류는 기록만 함
	const std::wstring message = reason; // reason이 아래에서 지울 m_stopReason일 수 있음
	m_callDepth++;
	Try([this] { m_content->Stop(*this); });
	m_callDepth--;
	m_isStopRequested = false;
	m_stopReason.clear();
	m_content.reset();

	// 콘텐츠가 만든 것을 치움
	m_flight    = Flight();
	m_following = {};
	m_isMouseDown[0] = m_isMouseDown[1] = false;
	m_physics.Stop();
	GetItems().Clear();
	m_world.SetControl(CameraControl::Free);

	// 저장해 둔 설정과 카메라로 되돌림
	GetSettings() = m_savedSettings;
	GetStyles().Restore(m_savedStyles);
	GetScene().Select({});
	GetScene().GetCamera().m_fovY = m_savedFovY;
	Apply(m_savedPose);
	if (m_wasGlobe && !GetSettings().isGlobe) GetScene().ReturnToKorea(); // 해외에서 시작했는데 평면으로 바꿨으면 되돌아갈 곳이 없음
	GetScene().ApplySettings();
	SetButtons({});
	SetMessage(message);
	if (m_onStop) m_onStop();
}

// 매 프레임: 카메라 이동, 물리 계산, 충돌 알림, 콘텐츠, 따라가는 카메라 순서로 진행
void ContentHost::Update(double seconds)
{
	if (!m_content || m_callDepth > 0) return; // 콘텐츠가 띄운 알림 창이 떠 있는 동안에는 타이머가 다시 불러도 멈춰 있음
	seconds = (std::min)(seconds, 0.1); // 화면이 오래 멈췄다 돌아와도 한꺼번에 건너뛰지 않게

	// 날아가는 카메라. 천천히 출발해 천천히 멈춤
	if (m_flight.isActive) {
		m_flight.elapsed += seconds;
		double timeRatio   = m_flight.seconds > 0.0 ? (std::min)(m_flight.elapsed / m_flight.seconds, 1.0) : 1.0;
		double smoothRatio = timeRatio * timeRatio * (3.0 - 2.0 * timeRatio);
		const Pose& from = m_flight.from;
		const Pose& to   = m_flight.to;
		auto mix = [smoothRatio](double start, double end) { return start + (end - start) * smoothRatio; };
		Pose pose{
			from.longitude + std::remainder(to.longitude - from.longitude, 360.0) * smoothRatio, // 가까운 쪽으로 돌아서 감
			mix(from.latitude, to.latitude),
			std::exp(mix(std::log(from.height + 500.0), std::log(to.height + 500.0))) - 500.0 + m_flight.hop * std::sin(Geo::kPi * smoothRatio),
			from.heading + std::remainder(to.heading - from.heading, 360.0) * smoothRatio,
			mix(from.tilt, to.tilt)
		};
		Apply(timeRatio < 1.0 ? pose : to);
		if (timeRatio >= 1.0) {
			m_flight.isActive = false;
			if (auto onArrive = std::move(m_flight.onArrive)) Call(onArrive);
		}
	}
	if (!m_content) return; // onArrive에서 콘텐츠를 끝냈으면 그만둠

	// 물리 계산과 충돌 알림
	m_physics.Update(seconds, GetItems());
	for (const ContactEvent& contact : m_physics.TakeContacts()) {
		Call([&] { m_content->OnContact(*this, contact); });
		if (!m_content) return;
	}

	Call([&] { m_content->Update(*this, seconds); });
	if (m_content && m_following.shapeId) UpdateFollow(seconds);
}

// 키 상태를 기억하고, 바뀌었으면 콘텐츠에 알림
void ContentHost::OnKey(int32_t key, bool isDown)
{
	if (key < 0 || key >= 256 || m_isKeyDown[key] == isDown) return; // 누르고 있을 때 되풀이되는 입력은 버림
	m_isKeyDown[key] = isDown;
	if (m_content) Call([&] { m_content->OnKey(*this, key, isDown); });
}

// 누르고 있던 키를 모두 뗀 것으로 함
void ContentHost::ReleaseKeys()
{
	for (int32_t key = 0; key < 256; key++) OnKey(key, false);
}

// 눌린 이동 키를 방향으로 바꿈. 대각선도 길이를 1로 맞춤
glm::dvec2 ContentHost::GetMoveInput() const
{
	auto getAxis = [this](int32_t plusKey, int32_t plusArrow, int32_t minusKey, int32_t minusArrow) {
		return (IsKeyDown(plusKey) || IsKeyDown(plusArrow) ? 1.0 : 0.0) - (IsKeyDown(minusKey) || IsKeyDown(minusArrow) ? 1.0 : 0.0);
	};
	glm::dvec2 input(getAxis('D', VK_RIGHT, 'A', VK_LEFT), getAxis('W', VK_UP, 'S', VK_DOWN));
	return input.x != 0.0 && input.y != 0.0 ? glm::normalize(input) : input;
}

// 물체를 따라다니기 시작
void ContentHost::Follow(int32_t shapeId, double lookHeight, double distance, double heading, double tilt)
{
	EndFollow(); // 다른 물체를 따라가고 있었으면 먼저 끝냄
	m_flight.isActive = false;
	m_world.SetControl(CameraControl::Follow);
	m_world.m_followDistance = distance;
	GetScene().GetCamera().m_heading = heading;
	GetScene().GetCamera().m_tilt    = tilt;
	m_following = {};
	m_following.shapeId    = shapeId;
	m_following.lookHeight = lookHeight;
	m_savedClearance = GetSettings().minClearance;
	GetSettings().minClearance = 0.5; // 낮은 물체를 따라갈 때 카메라가 들리지 않게
	UpdateFollow(0.0);
}

// 따라가는 물체 뒤로 카메라를 옮김
void ContentHost::UpdateFollow(double seconds)
{
	const World::Shape* shape = GetItems().GetShape(m_following.shapeId);
	if (!shape) { SetControl(CameraControl::Free); return; } // 따라가던 물체를 지움
	const World::WorldCamera& camera = GetScene().GetCamera();

	// 계단이나 턱을 오를 때 화면이 튀지 않게 높이만 조금 늦게 따라감
	double& height = m_following.baseHeight;
	const double wantedHeight = shape->lonLat.z + m_following.lookHeight;
	height = m_following.isFirst || std::abs(wantedHeight - height) > 5.0 ? wantedHeight // 처음이거나 5m 넘게 차이 나면 바로 맞춤
		: height + (wantedHeight - height) * (1.0 - std::exp(-seconds * 14.0));

	// 바라보는 곳과, 거기서 카메라가 있는 쪽 (동, 북, 위)
	const glm::dvec3 target(shape->lonLat.x, shape->lonLat.y, height);
	const double tilt    = camera.m_tilt * Geo::kDegToRad;
	const double heading = camera.m_heading * Geo::kDegToRad;
	const glm::dvec3 back(-std::sin(heading) * std::sin(tilt), -std::cos(heading) * std::sin(tilt), std::cos(tilt));

	// 벽이나 땅에 가리면 바로 당기고, 트이면 천천히 물러남. 벽에 붙으면 벽 안쪽이 보이므로 0.3m 앞에서 멈춤
	const double distance      = m_world.m_followDistance;
	const double openRatio     = m_physics.Raycast(target, GetOffset(target, back * (distance + 0.3)), m_following.shapeId).ratio; // 따라가는 물체 자신은 가리지 않음
	const double clearDistance = (std::max)(openRatio * (distance + 0.3) - 0.3, 0.3);
	double& seenDistance = m_following.seenDistance;
	seenDistance = m_following.isFirst || clearDistance < seenDistance ? clearDistance
		: seenDistance + (clearDistance - seenDistance) * (1.0 - std::exp(-seconds * 5.0));
	m_following.isFirst = false;

	const glm::dvec3 eye = GetOffset(target, back * seenDistance);
	Apply({ eye.x, eye.y, eye.z, camera.m_heading, camera.m_tilt });
}

// 카메라를 바로 옮기고 다시 그리게 함
void ContentHost::Apply(const Pose& pose)
{
	World::WorldCamera& camera = GetScene().GetCamera();
	camera.m_longitude = pose.longitude;
	camera.m_latitude  = pose.latitude;
	camera.m_height    = pose.height;
	camera.m_heading   = pose.heading;
	camera.m_tilt      = pose.tilt;
	camera.Update(GetScene().GetFrame());
	GetScene().ReDraw();
}

// 읽을 범위와 가장 자세한 줌을 정함
void ContentHost::SetArea(double west, double south, double east, double north, int32_t maxZoom)
{
	// 지형과 건물이 같은 곳에서 끝나도록 가장 넓은 건물 타일의 경계까지 넓힘
	const int32_t zoom = World::kBuildingMinZoom;
	glm::dvec2 minTile   = glm::floor(Geo::LonLatToTile({ west, north }, zoom)); // 타일 번호는 북쪽에서 남쪽으로 커짐
	glm::dvec2 maxTile   = glm::ceil(Geo::LonLatToTile({ east, south }, zoom));
	glm::dvec2 northWest = Geo::TileToLonLat(minTile, zoom);
	glm::dvec2 southEast = Geo::TileToLonLat(maxTile, zoom);
	GetSettings().area    = { northWest.x + 1e-7, southEast.y + 1e-7, southEast.x - 1e-7, northWest.y - 1e-7 }; // 옆 타일까지 걸치지 않게 조금 줄임
	GetSettings().maxZoom = maxZoom;
	GetScene().ApplySettings();
}

// 날아가던 것을 멈추고 카메라를 바로 옮김
void ContentHost::SetCamera(double longitude, double latitude, double height, double heading, double tilt)
{
	EndFollow();
	m_flight.isActive = false;
	Apply({ longitude, latitude, height, heading, tilt });
}

// 지금 자리에서 그 자리로 날아가기 시작
void ContentHost::FlyTo(double longitude, double latitude, double height, double heading, double tilt, double seconds, std::function<void()> onArrive)
{
	EndFollow();

	// 읽지 않는 곳에서 출발하면 보여 줄 것이 없으므로 바로 옮김
	const World::WorldCamera& camera = GetScene().GetCamera();
	const glm::dvec4& area = GetSettings().area; // (서, 남, 동, 북)
	if (camera.m_longitude < area.x || camera.m_longitude > area.z || camera.m_latitude < area.y || camera.m_latitude > area.w) seconds = 0.0;

	m_flight.from = { camera.m_longitude, camera.m_latitude, camera.m_height, camera.m_heading, camera.m_tilt };
	m_flight.to   = { longitude, latitude, height, heading, tilt };
	m_flight.seconds  = seconds;
	m_flight.elapsed  = 0.0;
	m_flight.isActive = true;
	// 멀리 갈 때는 높이 올라갔다 내려옴
	m_flight.hop = (std::max)(0.0,
		GetDistance({ camera.m_longitude, camera.m_latitude }, { longitude, latitude }) * 0.4 - (std::max)(camera.m_height, height));
	m_flight.onArrive = std::move(onArrive);

	// 시간이 0이면 바로 옮김. onArrive는 늘 다음 Update에서 불러 부르는 순서가 바뀌지 않게 함
	if (seconds <= 0.0) Apply(m_flight.to);
}

// 그 지점이 화면 가운데에 오는 자리를 구해 날아감
void ContentHost::FlyAround(double longitude, double latitude, double distance, double heading, double tilt, double seconds, std::function<void()> onArrive)
{
	glm::dvec2 eye = GetMovedLonLat({ longitude, latitude }, heading + 180.0, distance * std::sin(tilt * Geo::kDegToRad));
	FlyTo(eye.x, eye.y, GetGroundHeight(longitude, latitude) + distance * std::cos(tilt * Geo::kDegToRad), heading, tilt, seconds, std::move(onArrive));
}

// 출발점에서 도착점을 잇는 직선을 그 자리의 동·북·위 방향으로 나눔 (m)
static glm::dvec3 GetLocalDirection(const glm::dvec2& from, const glm::dvec2& to)
{
	World::WorldFrame globe;
	globe.m_isGlobe = true;
	return glm::transpose(globe.GetAxes({ from, 0.0 })) * (globe.ToWorld({ to, 0.0 }) - globe.ToWorld({ from, 0.0 }));
}

// 그 자리의 동·북·위로 몇 m 옮긴 곳 (경도, 위도, 해발)
glm::dvec3 ContentHost::GetOffset(const glm::dvec3& from, const glm::dvec3& eastNorthUp)
{
	World::WorldFrame globe;
	globe.m_isGlobe = true;
	return globe.ToLonLat(globe.ToWorld(from) + globe.GetAxes(from) * eastNorthUp);
}

// 출발점에서 도착점을 바라보는 방위 (0 이상 360 미만의 도)
double ContentHost::GetAzimuth(const glm::dvec2& from, const glm::dvec2& to)
{
	glm::dvec3 direction = GetLocalDirection(from, to);
	return std::fmod(std::atan2(direction.x, direction.y) * Geo::kRadToDeg + 360.0, 360.0);
}

// 두 점 사이 타원체의 휘어진 정도를 반지름으로 하는 원호의 길이 (m)
double ContentHost::GetDistance(const glm::dvec2& from, const glm::dvec2& to)
{
	double latitude            = (from.y + to.y) * 0.5 * Geo::kDegToRad; // 두 점의 가운데
	double azimuth             = GetAzimuth(from, to) * Geo::kDegToRad;
	double eccentricitySquared = Geo::kFlattening * (2.0 - Geo::kFlattening); // 타원체 이심률의 제곱

	// 가운데 위도에서 동서 방향과 남북 방향의 곡률 반지름을 구해 가는 방향의 반지름으로 합침
	double eastRadius  = Geo::kSemiMajor / std::sqrt(1.0 - eccentricitySquared * std::sin(latitude) * std::sin(latitude));
	double northRadius = eastRadius * (1.0 - eccentricitySquared) / (1.0 - eccentricitySquared * std::sin(latitude) * std::sin(latitude));
	double radius      = 1.0 / (std::cos(azimuth) * std::cos(azimuth) / northRadius + std::sin(azimuth) * std::sin(azimuth) / eastRadius);
	return 2.0 * radius * std::asin((std::min)(glm::length(GetLocalDirection(from, to)) / (2.0 * radius), 1.0));
}

// 그 방위로 distance(m)만큼 간 곳의 경위도. 음수면 반대쪽으로 감
glm::dvec2 ContentHost::GetMovedLonLat(const glm::dvec2& from, double azimuth, double distance)
{
	if (distance < 0.0) return GetMovedLonLat(from, azimuth + 180.0, -distance);
	World::WorldFrame globe;
	globe.m_isGlobe = true;

	// 지구를 반지름 6371km인 구로 보고 어림한 위치
	const double angle         = distance / 6371000.0; // 간 거리를 지구 중심에서 본 각 (라디안)
	const double azimuthRadian = azimuth * Geo::kDegToRad;
	glm::dvec3 local(std::sin(azimuthRadian) * std::sin(angle), std::cos(azimuthRadian) * std::sin(angle), std::cos(angle) - 1.0);
	glm::dvec2 to(globe.ToLonLat(globe.ToWorld({ from, 0.0 }) + globe.GetAxes({ from, 0.0 }) * (local * 6371000.0)));

	for (int32_t i = 0; i < 3; i++) { // 구로 어림한 거리를 타원체 거리에 맞춤
		double distanceRatio = distance / (std::max)(GetDistance(from, to), 1e-6);
		if (std::abs(distanceRatio - 1.0) < 1e-9) break;
		to = from + glm::dvec2(std::remainder(to.x - from.x, 360.0), to.y - from.y) * distanceRatio;
		to.x = std::remainder(to.x, 360.0);
	}
	return to;
}

// 그 방위로 가는 길을 count 등분한 점들. 높이는 모두 height
std::vector<glm::dvec3> ContentHost::GetPath(const glm::dvec2& from, double azimuth, double distance, double height, int32_t count)
{
	std::vector<glm::dvec3> points{ { from, height } };
	for (int32_t i = 1; i <= count; i++) points.push_back({ GetMovedLonLat(from, azimuth, distance * i / count), height });
	return points;
}

// 검사 모드에서 목표까지 걸어 보고 걸린 시간과 거리를 글로 돌려줌
std::string ContentHost::TestWalk(double longitude, double latitude, double limit)
{
	const World::Shape* shape = m_following.shapeId ? GetItems().GetShape(m_following.shapeId) : nullptr;
	if (!shape) return "walk: 따라가는 물체가 없음";
	const glm::dvec3 start = shape->lonLat;
	double seconds             = 0.0; // 걸은 시간 (초)
	double slowestMilliseconds = 0.0; // 가장 오래 걸린 물리 계산 (ms)

	// 목표에 0.5m 안으로 다가갈 때까지 1초에 60번씩 진행
	OnKey('W', true);
	while (seconds < limit && m_following.shapeId) {
		shape = GetItems().GetShape(m_following.shapeId);
		if (!shape || GetDistance(glm::dvec2(shape->lonLat), { longitude, latitude }) < 0.5) break;
		GetScene().GetCamera().m_heading = GetAzimuth(glm::dvec2(shape->lonLat), { longitude, latitude });
		Update(1.0 / 60.0);
		slowestMilliseconds = (std::max)(slowestMilliseconds, m_physics.m_lastMilliseconds);
		seconds += 1.0 / 60.0;
	}
	OnKey('W', false);

	// 결과
	shape = m_following.shapeId ? GetItems().GetShape(m_following.shapeId) : nullptr;
	if (!shape) return "walk: 끝남";
	char text[256];
	snprintf(text, sizeof(text), "walk: %.2f초 동안 %.2f m, 남은 거리 %.2f m, 머리 높이 %.2f -> %.2f m, 물리 최대 %.2f ms",
		seconds, GetDistance(glm::dvec2(start), glm::dvec2(shape->lonLat)), GetDistance(glm::dvec2(shape->lonLat), { longitude, latitude }),
		start.z, shape->lonLat.z, slowestMilliseconds);
	return text;
}
