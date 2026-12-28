#pragma once
#include <string>
#include "World/WorldScene.h"
#include "World/BuildingAttributes.h"

struct KeyState;
enum class CameraControl;

// 3D 지도 화면의 조작. 창의 마우스·키보드 입력을 받아 카메라를 움직이고 건물을 고른다
class WorldMode
{
public:
	bool Initialize(const std::wstring& tileFile, const std::wstring& worldFile, const std::wstring& apiKey, const std::wstring& shpFolder);
	bool IsReady() const { return m_isReady; }
	World::WorldScene& GetScene() { return m_scene; }
	void Shutdown() { m_scene.Shutdown(); m_isReady = false; }

	// 창 안에서 3D 지도가 차지하는 영역 (픽셀)
	void SetViewport(int32_t x, int32_t width, int32_t height)
	{
		m_x      = x;
		m_width  = width;
		m_height = height;
		m_scene.ReDraw();
	}
	void Render() { m_scene.Render(m_x, 0, m_width, m_height); }

	void OnButtonDown(bool isLeft, CPoint point);
	void OnButtonUp(bool isLeft, CPoint point);
	void OnMouseMove(CPoint point);
	void OnWheel(double steps, CPoint point);
	void OnCancel() { m_isLeftDown = m_isRightDown = false; } // 창을 바꾸는 등으로 마우스를 놓친 경우
	bool IsDragging() const { return m_isLeftDown || m_isRightDown; }
	void UpdateKeys(const KeyState& keys, double seconds);    // seconds: 직전 호출 뒤 지난 시간
	const std::wstring& GetShpFolder() const { return m_attributes.GetFolder(); }
	void SetControl(CameraControl control);                   // 콘텐츠가 카메라 조작을 제한
	double m_followDistance = 8.0;                            // 물체를 따라다닐 때 떨어진 거리 (m). 휠로 바뀜

	std::function<void(const World::PickResult&)> m_onClick;  // 끌지 않고 눌렀다 뗐을 때

	// 검사 모드: 마우스 조작을 흉내 내고 커서 아래 지점이 얼마나 벗어났는지 잰다 (화면 위치 0~1)
	std::string TestControl(const std::string& kind, double x0, double y0, double x1, double y1);
	CString DescribePick(const World::PickResult& pick) const; // 고른 위치와 건물 속성을 글로

private:
	// 창 좌표(픽셀)를 3D 지도 영역의 -1~1 좌표로 바꿈
	void ToNdc(CPoint point, double& x, double& y) const
	{
		x = (point.x - m_x + 0.5) / m_width * 2.0 - 1.0;
		y = 1.0 - (point.y + 0.5) / m_height * 2.0;
	}
	bool FindSurface(CPoint point, glm::dvec3& world) const; // 커서 아래 지형·건물, 없으면 높이 0m 면

	World::WorldScene         m_scene;           // 3D 지도
	World::BuildingAttributes m_attributes;      // 건물 속성 읽기
	bool                      m_isReady = false; // 타일 파일을 열어 그릴 수 있는지
	CameraControl             m_control{};       // 지금 허용된 카메라 조작
	int32_t m_x = 0, m_width = 1, m_height = 1;  // 창 안에서 3D 지도의 영역 (픽셀)

	bool       m_isLeftDown  = false;  // 왼쪽 버튼을 누르고 있는지
	bool       m_isRightDown = false;  // 오른쪽 버튼을 누르고 있는지
	bool       m_isDragged   = false;  // 누른 뒤 5픽셀 이상 움직였는지
	bool       m_hasGrab     = false;  // 누른 곳에 땅이나 건물이 있었는지
	CPoint     m_downPoint;            // 버튼을 누른 위치
	CPoint     m_lastPoint;            // 직전 마우스 위치
	glm::dvec3 m_grab{ 0.0 };          // 끌기 시작한 지점 (월드 좌표)
	glm::dvec3 m_grabLonLat{ 0.0 };    // 끌기 시작한 지점 (경도, 위도, 높이)
	double     m_grabDistance = 0.0;   // 끌기 시작할 때 카메라와 그 지점의 거리 (m)
};
