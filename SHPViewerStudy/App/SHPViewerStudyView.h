#pragma once

#include <string>
#include "UI/CPanelLeft.h"
#include "UI/CPanelRight.h"

#include "LayerManager.h"
#include "Render/Renderer.h"
#include "Parser/SHPLoader.h"
#include "CameraManager.h"
#include "EditObject.h"
#include "Inspect/InspectRunner.h"
#include "WorldMode.h"
#include "MeasureTool.h"
#include "Content/Content.h"


// 키보드 버튼 눌림 상태 관리
struct KeyState
{
	bool keyW = false, keyA = false, keyS = false, keyD = false; // 로컬 이동
	bool keyR = false, keyF = false; // 로컬 줌인 줌아웃
	bool keyQ = false, keyE = false; // 로절 회전
	bool keyUp = false, keyDown = false, keyLeft = false, keyRight = false; // 로컬 회전

	bool keyI = false, keyJ = false, keyK = false, keyL = false; // 월드 이동
	bool keyU = false, keyO = false; // 월드 줌인 줌아웃
	bool numPad7 = false, numPad9 = false; // 월드 회전
	bool numPad8 = false, numPad4 = false, numPad5 = false, numPad6 = false; // 월드 회전
};

class CSHPViewerStudyDoc;

class CSHPViewerStudyView : public CView
{
private:
	UISize		     m_uiSize;       // ui 크기 정보
	UIState          m_uiState;      // ui버튼 눌림 상태
	KeyState         m_keyState;     // 키보드 눌림 상태
	CLeftPanel       m_panelLeft;    // 좌측 패널
	CRightPanel      m_panelRight;   // 우측 패널
	LayerManager	 m_layerManager; // 레이어 클래스
	SHPLoader        m_shpLoader;    // shp로더 클래스
	CameraManager    m_camera;       // 카메라 클래스
	InspectRunner    m_inspect;      // 검사 모드 (명령줄 /inspect)
	WorldMode        m_world;        // 3D 지도
	MeasureTool      m_measure{ m_world.GetScene() }; // 거리 재기, 일조 시간
	ContentHost      m_content{ m_world };            // 지도 위에서 돌아가는 콘텐츠
	bool             m_isWorldMode = false;           // true: 3D 지도, false: SHP 편집 화면

	// 업데이트 주기 조절
	std::chrono::steady_clock::time_point m_lastTime; // 측정 시간
	float   m_updatePeriod   = 0.5f; // 업데이트 주기 (fpa, 렌더 객체 수 등)
	float   m_deltaTimeStack = 0.0f; // 델타타임 누적
	int32_t m_frameCount     = 0;    // 프레임 카운트

	// 마우스, 좌표 정보
	bool   m_isLButtonDragging = false; // 마우스 좌클릭 눌림 상태
	bool   m_isRButtonDragging = false; // 마우스 우클릭 눌림 상캐
	CPoint m_mouseClientPos;            // 마우스 스크린 좌표
	glm::dvec3 m_rayStart;
	glm::dvec3 m_rayDir;
	glm::dvec3 m_hitPoint;              // 스크린 -> 월드 좌표, TODO: 언젠가 지우기

	// 연속 피킹
	bool  m_isUpdatePicking        = false;
	float m_pickingUpdateTimeStack = 0.0f;
	float m_pickingUpdatePeriod    = 0.02f;

	// 성능 측정, 디버그 용도
	bool   m_autoPanning = false;
	double m_panTime     = 0.0; // 경과 시간(초)
	double m_panDuration = 8.0; // 왕복 총 시간(초)
	double m_panRangeX   = 0.0; // 좌우 이동 폭(미터)
	glm::dvec3 m_panCenter;     // 왕복 중심 위치


protected:
	CSHPViewerStudyView() noexcept : m_panelLeft(m_uiSize), m_panelRight(m_uiSize) {}
	DECLARE_DYNCREATE(CSHPViewerStudyView)

	afx_msg int  OnCreate(LPCREATESTRUCT lpCreateStruct);               // 초기 생성
	afx_msg void OnSize(UINT nType, int clientWidth, int clientHeight); // 창 크기 변경
	afx_msg void OnDestroy();				 // 창 닫기
	afx_msg BOOL OnEraseBkgnd(CDC* pDC);	 // 깜빡임 제거, 다시 지웠다 그리기 없애기
	afx_msg void OnTimer(UINT_PTR nIDEvent); // 타이머, 반복 실행

	afx_msg void OnLButtonDown(UINT nFlags, CPoint point); // 마우스 좌클릭 누르기
	afx_msg void OnLButtonUp  (UINT nFlags, CPoint point); // 마우스 좌클릭 떼기
	afx_msg void OnRButtonDown(UINT nFlags, CPoint point); // 마우스 우클릭 누르기
	afx_msg void OnRButtonUp  (UINT nFlags, CPoint point); // 마우스 우클릭 떼기
	afx_msg void OnMouseMove  (UINT nFlags, CPoint point); // 마우스 이동
	afx_msg BOOL OnMouseWheel (UINT nFlags, short zDelta, CPoint point); // 마우스 휠

	afx_msg void OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags); // 키보드 키 누르기
	afx_msg void OnKeyUp  (UINT nChar, UINT nRepCnt, UINT nFlags); // 키보드 키 떼기

	virtual BOOL PreTranslateMessage(MSG* message); // 다른 컨트롤에 초점이 있을 때의 Esc, Alt와 함께 뗀 키 처리
	afx_msg void OnKillFocus(CWnd* pNewWnd);        // 다른 창으로 이동
	afx_msg void OnCaptureChanged(CWnd* pWnd);      // 마우스를 놓침
	afx_msg void OnLButtonDblClk(UINT nFlags, CPoint point); // 좌클릭 두 번
	afx_msg void OnRButtonDblClk(UINT nFlags, CPoint point); // 우클릭 두 번
	afx_msg void OnMouseLeave();                    // 커서가 지도 밖으로 나감
	afx_msg void OnDropFiles(HDROP hDropInfo); // 파일 끌어다 놓기
	afx_msg void OnFileOpenFolder();           // 폴더 열기
	afx_msg void OnFileOpenShp();	           // 파일 열기
	afx_msg void OnFileSaveLayer();	           // 변경된 레이어 저장
	DECLARE_MESSAGE_MAP()

public:
	CSHPViewerStudyDoc* GetDocument() const;
	virtual ~CSHPViewerStudyView() {}
	virtual BOOL PreCreateWindow(CREATESTRUCT& cs);
	virtual void OnDraw(CDC* pDC);
	
	void UpdateViewport(int32_t clientWidth, int32_t clientHeight);
	void LinkCallbacksToUI();                      // 좌측 패널 콜백 연결
	void InputKey(float deltaTime);                // 키 입력
	glm::dvec3 ClientToWorldPos(CPoint clientPos); // 피킹 위치
	glm::dvec3 PickingObj(CPoint clientPos);       // 피킹 객체
	void OpenShpFiles(const std::vector<std::filesystem::path>& paths); // SHP 여러 개 읽기, 읽지 못한 파일은 알림
	void OpenFileCommon();                         // 파일 열기 공통 (파일 연 이후 공통동작)
	bool IsInUIPanel(const CPoint& mousePoint) const { return mousePoint.x < m_panelLeft.GetWidth() || mousePoint.x > m_uiSize.clientWidth - m_panelRight.GetWidth(); } // UI 마우스 이벤트가 3D 영역인지 판별
	int32_t SaveLayers(const std::vector<int32_t>& layerIds); // 레이어 저장, 저장하지 못한 이유를 알리고 그 수를 반환
	bool ConfirmSaveBeforeClose();
	bool SelectEditObject(CPoint clientPos);       // 편집할 객체 선택
	bool FinishEdit(bool canCancel);               // 진행 중인 편집 저장/버리기
	bool ConfirmDeleteObject();                    // 객체 삭제 확인

	void SetWorldMode(bool isWorld);                    // 3D 지도 / 편집 화면 전환
	void OnWorldControl(int32_t id, int32_t value);     // 3D 지도 탭의 버튼·슬라이더
	void UpdateWorldInfo(float fps);                    // 3D 지도 탭 안내문
	void RenderWorld();                                 // 3D 지도 한 프레임 그리기
	bool DrawNextFrame();                               // 콘텐츠 실행 중 다음 화면 그리기, 그렸으면 true
	void UpdateFrame();                                 // 한 프레임의 입력·콘텐츠·안내문 갱신
	bool m_isIdleDrawing = false;                       // DrawNextFrame이 그리는 중이라 타이머는 쉼
	void UpdateWorldPage();                             // 지도 설정을 3D 지도 탭에 반영
	void StartRebuild();                                // 화면 가운데 부근의 건물 타일을 원본 SHP에서 다시 만듦
	void CheckRebuild();                                // 변환 프로그램이 끝났으면 결과를 지도에 반영
	HANDLE m_converter = nullptr;                       // 실행 중인 변환 프로그램
	void StartContent(int32_t index, const std::vector<int32_t>& choices = {}); // 콘텐츠 시작, 음수면 끝내기. choices: 설정마다 고른 번호
	std::string GetLayerId(int32_t index);              // 화면 목록에서 위에서부터 센 레이어의 이름
	void ShowEarth(int32_t index, bool isShown);        // 지구 표현을 켜고 끔. -1이면 모두
	void AddConfigLayers();                             // config.ini에 적은 지도 그림을 레이어로 더함
	void ShowPickedInfo(const World::PickResult& pick); // 클릭한 곳의 건물 정보 표시
	void ShowResult(const CString& text);               // 오른쪽 패널에 글 표시, 빈 글이면 패널을 닫음
	void SaveWindow(const std::string& name);           // 검사 모드: 창 전체를 그림으로 저장
	void StartInspect();                                // 명령줄에 /inspect가 있으면 검사 모드 시작

	// 테스트용
	void TestTimeAboutAltitude(double altitude);   // 카메라 자동 이동 (동일 환경에서 디버그 데이터 수집)
};

/*
#ifndef _DEBUG   SHPViewerStudyView.cpp의 디버그 버전
inline CSHPViewerStudyDoc* CSHPViewerStudyView::GetDocument() const
   { return reinterpret_cast<CSHPViewerStudyDoc*>(m_pDocument); }
#endif
*/ // 프로그램 생성 시 기본으로 있던 부분