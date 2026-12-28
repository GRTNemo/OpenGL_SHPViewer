#include "pch.h"
#include "framework.h"
#include "SHPViewerStudyView.h"
#include "WorldMode.h"
#include "Content/Content.h"

// 타일 파일을 열고 건물 속성 읽기를 연결
bool WorldMode::Initialize(const std::wstring& tileFile, const std::wstring& worldFile, const std::wstring& apiKey, const std::wstring& shpFolder)
{
	m_isReady = m_scene.Initialize(tileFile, worldFile, apiKey);
	if (!m_isReady) return false;

	m_attributes.Initialize(m_scene.GetTileFile(), shpFolder);
	if (m_attributes.HasSource())
		m_scene.SetFactsReader([this](const std::vector<World::BuildingRecord>& records) { return m_attributes.ReadFacts(records); });
	return m_isReady;
}

// 커서 아래 지점의 월드 좌표 찾기
bool WorldMode::FindSurface(CPoint point, glm::dvec3& world) const
{
	double x, y;
	ToNdc(point, x, y);
	World::PickResult pick = m_scene.Pick(x, y);
	const World::WorldCamera& camera = const_cast<World::WorldScene&>(m_scene).GetCamera();
	if (pick.isHit) { world = camera.m_eye + camera.GetRay(x, y) * pick.distance; return true; }

	return World::WorldCamera::HitSurface(const_cast<World::WorldScene&>(m_scene).GetFrame(), camera.m_eye, camera.GetRay(x, y), 0.0, world);
}

// 마우스로 한 일을 콘텐츠에 알림
bool WorldMode::SendMouse(MouseAction action, bool isLeft, double wheel, CPoint point)
{
	if (!m_onMouse) return false;
	double x, y;
	ToNdc(point, x, y);
	return m_onMouse({ action, isLeft, wheel, glm::vec2(x, y) });
}

// 커서 아래에서 누름을 받는 화면 상자
int32_t WorldMode::FindPanel(CPoint point)
{
	double x, y;
	ToNdc(point, x, y);
	return m_scene.GetItems().FindPanel(glm::vec2(x, y), glm::vec2(m_width, m_height));
}

// 마우스를 놓치면 누르고 있던 것을 모두 취소함. 버튼을 떼면서 놓은 것이면 할 일이 없음
void WorldMode::OnCancel()
{
	if (!IsDragging()) return;
	m_isLeftDown = m_isRightDown = m_isTaken[0] = m_isTaken[1] = false;
	m_pressedButton = 0;
	m_scene.GetItems().SetActiveButtons(0, 0);
	SendMouse(MouseAction::Cancel, true, 0.0, m_lastPoint);  // 누르지 않았던 버튼이면 ContentHost가 버림
	SendMouse(MouseAction::Cancel, false, 0.0, m_lastPoint);
}

// 마우스 버튼 누름: 화면 단추, 콘텐츠, 카메라 순서로 받음. 카메라는 끌기의 기준이 되는 지점을 기억
void WorldMode::OnButtonDown(bool isLeft, CPoint point)
{
	bool& isTaken = m_isTaken[isLeft ? 0 : 1];
	m_lastPoint = point;
	isTaken     = true;
	if (const int32_t panel = FindPanel(point)) {
		if (isLeft && m_scene.GetItems().GetPanel(panel)->isButton) m_pressedButton = panel;
		m_scene.GetItems().SetActiveButtons(panel, m_pressedButton);
		return;
	}
	if (SendMouse(MouseAction::Down, isLeft, 0.0, point) || !isTaken) return; // isTaken이 false면 콘텐츠가 알림 창을 띄워 마우스를 놓친 것
	isTaken = false;

	(isLeft ? m_isLeftDown : m_isRightDown) = true;
	m_isDragged = false;
	m_downPoint = m_lastPoint = point;
	m_hasGrab   = FindSurface(point, m_grab);
	if (!m_hasGrab) return;

	m_grabLonLat   = m_scene.GetFrame().ToLonLat(m_grab);
	m_grabDistance = glm::length(m_grab - m_scene.GetCamera().m_eye);
}

// 마우스 버튼 뗌: 끌지 않았으면 클릭으로 알림
void WorldMode::OnButtonUp(bool isLeft, CPoint point)
{
	bool& isDown = isLeft ? m_isLeftDown : m_isRightDown;
	m_isTaken[isLeft ? 0 : 1] = false;
	if (isLeft && m_pressedButton) {
		const int32_t button = m_pressedButton, under = FindPanel(point);
		m_pressedButton = 0;
		m_scene.GetItems().SetActiveButtons(under, 0);
		if (under == button && m_onPanel) m_onPanel(button); // 누른 단추 위에서 떼야 누른 것
		return;
	}
	if (SendMouse(MouseAction::Up, isLeft, 0.0, point)) { isDown = false; return; }
	if (isDown && isLeft && !m_isDragged && m_onClick) {
		double x, y;
		ToNdc(point, x, y);
		m_onClick(m_scene.Pick(x, y));
	}
	isDown = false;
}

// 마우스 끌기: 왼쪽은 지도 이동, 오른쪽은 잡은 지점을 중심으로 회전
void WorldMode::OnMouseMove(CPoint point)
{
	CPoint delta = point - m_lastPoint;
	m_lastPoint = point;
	if (!m_isLeftDown && !m_isRightDown) m_scene.GetItems().SetActiveButtons(FindPanel(point), m_pressedButton);
	if (m_pressedButton || SendMouse(MouseAction::Move, true, 0.0, point)) return;
	if (!m_isLeftDown && !m_isRightDown) return;
	if (!m_isDragged && std::abs(point.x - m_downPoint.x) + std::abs(point.y - m_downPoint.y) < 5) return; // 손떨림은 클릭으로 봄
	m_isDragged = true;

	World::WorldCamera& camera = m_scene.GetCamera();
	const World::WorldFrame& frame = m_scene.GetFrame();

	// 콘텐츠가 카메라 조작을 제한한 경우
	if (m_control == CameraControl::Locked) return;
	if (m_control == CameraControl::LookAround) { // 풍경을 잡아끄는 느낌으로 제자리에서 돌아봄
		double degrees = camera.m_fovY / m_height; // 1픽셀에 해당하는 각도
		camera.m_heading -= delta.x * degrees;
		camera.m_tilt = std::clamp(camera.m_tilt + delta.y * degrees, 20.0, 110.0);
		camera.Update(frame);
		m_scene.ReDraw();
		return;
	}
	if (m_control == CameraControl::Follow) { // 따라가는 물체를 가운데 두고 돌아봄. 위치는 ContentHost가 매 프레임 정함
		camera.m_heading += delta.x * 0.25;
		camera.m_tilt = std::clamp(camera.m_tilt - delta.y * 0.25, 10.0, 105.0);
		return;
	}

	if (m_isLeftDown && m_hasGrab) { // 잡은 지점이 커서를 따라오게 이동
		double x, y;
		ToNdc(point, x, y);
		glm::dvec3 hit;
		if (!World::WorldCamera::HitSurface(frame, camera.m_eye, camera.GetRay(x, y), m_grabLonLat.z, hit)) return;
		if (glm::length(hit - camera.m_eye) > (std::max)(m_grabDistance * 4.0, 200.0)) return; // 지평선 근처에서 갑자기 멀리 가지 않게
		glm::dvec3 lonLat = frame.ToLonLat(hit);
		camera.m_longitude += std::remainder(m_grabLonLat.x - lonLat.x, 360.0);
		camera.m_latitude  += m_grabLonLat.y - lonLat.y;
		camera.Update(frame);
	}
	if (m_isRightDown && m_hasGrab) camera.Orbit(frame, m_grab, delta.x * 0.25, -delta.y * 0.25);
	m_scene.ReDraw();
}

// 휠: 커서 아래 지점을 향해 확대·축소
void WorldMode::OnWheel(double steps, CPoint point)
{
	if (SendMouse(MouseAction::Wheel, true, steps, point)) return;
	World::WorldCamera& camera = m_scene.GetCamera();

	// 콘텐츠가 카메라 조작을 제한한 경우
	if (m_control == CameraControl::Locked) return;
	if (m_control == CameraControl::LookAround) { // 망원경처럼 당겨 봄
		camera.m_fovY = std::clamp(camera.m_fovY * std::pow(0.9, steps), 12.0, 60.0);
		m_scene.ReDraw();
		return;
	}
	if (m_control == CameraControl::Follow) { // 따라가는 물체와의 거리
		m_followDistance = std::clamp(m_followDistance * std::pow(0.85, steps), 2.0, 60.0);
		return;
	}

	glm::dvec3 target;
	if (!FindSurface(point, target)) return;
	double factor   = std::pow(0.82, steps); // 거리에 곱할 값. 1보다 작으면 다가감
	double distance = glm::length(target - camera.m_eye);
	if (distance * factor < 4.0) return;
	if (factor > 1.0 && camera.m_height * factor > (m_scene.GetFrame().m_isGlobe ? 3.0e7 : 2.0e6)) return;

	camera.ZoomTo(m_scene.GetFrame(), target, factor);
	m_scene.ReDraw();
}

// 눌린 키에 따라 카메라를 이동·회전
void WorldMode::UpdateKeys(const KeyState& keys, double seconds)
{
	seconds = (std::min)(seconds, 0.1); // 한 번에 0.1초어치보다 많이 움직이지 않게
	World::WorldCamera& camera = m_scene.GetCamera();

	auto getAxis = [](bool isPlus, bool isMinus) { return (isPlus ? 1.0 : 0.0) - (isMinus ? 1.0 : 0.0); };
	double right   = getAxis(keys.keyD || keys.keyL, keys.keyA || keys.keyJ);
	double forward = getAxis(keys.keyW || keys.keyI, keys.keyS || keys.keyK);
	double up      = getAxis(keys.keyF || keys.keyO, keys.keyR || keys.keyU);
	double turn    = getAxis(keys.keyE || keys.keyRight || keys.numPad6 || keys.numPad9, keys.keyQ || keys.keyLeft || keys.numPad4 || keys.numPad7);
	double pitch   = getAxis(keys.keyUp || keys.numPad8, keys.keyDown || keys.numPad5);

	// 콘텐츠가 카메라 조작을 제한한 경우
	if (m_control == CameraControl::Locked) return;
	if (m_control == CameraControl::Follow) { // 나머지 키는 콘텐츠가 씀
		camera.m_heading += (getAxis(keys.keyE, keys.keyQ)) * 120.0 * seconds;
		return;
	}
	if (m_control == CameraControl::LookAround) right = forward = up = 0.0;
	if (right == 0.0 && forward == 0.0 && up == 0.0 && turn == 0.0 && pitch == 0.0) return;

	// 이번에 움직일 거리 (m). 높이 있을수록 빠르게
	double speed = (std::max)(camera.m_height - m_scene.GetGroundHeight(camera.m_longitude, camera.m_latitude), 15.0) * 1.2 * seconds;
	camera.m_heading += turn * 60.0 * seconds;
	camera.m_tilt = std::clamp(camera.m_tilt + pitch * 45.0 * seconds, 0.0, 120.0);
	camera.Move(m_scene.GetFrame(), right * speed, forward * speed, up * speed);
	m_scene.ReDraw();
}

// 카메라 조작 제한을 바꿈. 돌아보기에서 당겨 본 시야각은 처음 값으로 되돌림
void WorldMode::SetControl(CameraControl control)
{
	if (m_control == CameraControl::LookAround) m_scene.GetCamera().m_fovY = 45.0;
	m_control = control;
	m_isLeftDown = m_isRightDown = false;
}

// 고른 위치와 건물 속성을 화면에 보여 줄 글로 만듦
CString WorldMode::DescribePick(const World::PickResult& pick) const
{
	CString text;
	text.Format(_T("경도 %.6f\n위도 %.6f\n높이 %.1f m\n"), pick.lonLat.x, pick.lonLat.y, pick.lonLat.z);
	if (!pick.isBuilding) return text;

	const LPCTSTR sources[] = { _T("높이 값"), _T("층수로 계산"), _T("바닥 넓이로 추정") }; // 건물 높이를 알아낸 방법
	text.AppendFormat(_T("\n건물 높이 %.1f m (%s)\n"), pick.building.height, sources[(std::min)(static_cast<int>(pick.building.heightSource), 2)]);
	if (const_cast<World::WorldScene&>(m_scene).GetSettings().isShowRelief) text.AppendFormat(_T("바닥 해발 %.1f m\n"), pick.building.ground); // 높낮이를 끄면 실제 값이 아님
	text += _T("\n");
	for (const auto& [name, value] : m_attributes.Read(pick.building)) text.AppendFormat(_T("%s: %s\n"), name.c_str(), value.c_str());
	return text;
}

// 화면 위치를 창 좌표로 바꿔 실제 마우스 함수를 부름
void WorldMode::TestMouse(const std::string& kind, double x, double y, double steps)
{
	const CPoint point(m_x + static_cast<int32_t>((x * 0.5 + 0.5) * m_width), static_cast<int32_t>((0.5 - y * 0.5) * m_height));
	if (kind == "down")  OnButtonDown(true, point);
	if (kind == "up")    OnButtonUp(true, point);
	if (kind == "rdown") OnButtonDown(false, point);
	if (kind == "rup")   OnButtonUp(false, point);
	if (kind == "move")  OnMouseMove(point);
	if (kind == "wheel") OnWheel(steps, point);
	if (kind == "cancel") OnCancel();
}

// 마우스 조작을 흉내 내고 잡은 지점이 화면에서 얼마나 벗어났는지 잼
std::string WorldMode::TestControl(const std::string& kind, double x0, double y0, double x1, double y1)
{
	auto toPoint = [&](double x, double y) { return CPoint(m_x + static_cast<int32_t>(x * m_width), static_cast<int32_t>(y * m_height)); };
	CPoint from = toPoint(x0, y0);
	CPoint to   = kind == "wheel" ? from : toPoint(x1, y1);
	glm::dvec3 before;
	if (!FindSurface(from, before)) return kind + ": 시작 지점이 땅이 아님";
	double startDistance = glm::length(before - m_scene.GetCamera().m_eye);

	// 휠은 x1번 y1칸씩 굴리고, 끌기는 20번에 나눠 움직임
	if (kind == "wheel") {
		for (int32_t i = 0; i < static_cast<int32_t>(x1); i++) OnWheel(y1, from);
	}
	else {
		OnButtonDown(kind == "drag", from);
		for (int32_t i = 1; i <= 20; i++) OnMouseMove(CPoint(from.x + (to.x - from.x) * i / 20, from.y + (to.y - from.y) * i / 20));
		OnButtonUp(kind == "drag", to);
	}

	// 처음 잡은 지점이 지금 화면 어디에 있는지: 돌리기와 확대는 제자리, 끌기는 커서 위치여야 함
	const World::WorldCamera& camera = m_scene.GetCamera();
	double x, y;
	ToNdc(kind == "orbit" ? from : to, x, y);
	glm::dvec3 toPointDirection = glm::normalize(before - camera.m_eye);
	double angle = std::acos(std::clamp(glm::dot(toPointDirection, camera.GetRay(x, y)), -1.0, 1.0));
	char text[256];
	snprintf(text, sizeof(text), "%s: 어긋남 %.2f px, 거리 %.1f -> %.1f m, 방위 %.1f, 숙임 %.1f, 높이 %.1f", kind.c_str(),
		angle / glm::radians(camera.m_fovY) * m_height, startDistance, glm::length(before - camera.m_eye), camera.m_heading, camera.m_tilt, camera.m_height);
	return text;
}
