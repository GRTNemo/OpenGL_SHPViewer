#include "pch.h"
#include "framework.h"

// SHARED_HANDLERS는 미리 보기, 축소판 그림 및 검색 필터 처리기를 구현하는 ATL 프로젝트에서 정의할 수 있으며 해당 프로젝트와 문서 코드를 공유하도록 해 줍니다.
#ifndef SHARED_HANDLERS
#include "SHPViewerStudy.h"
#endif

#include "SHPViewerStudyDoc.h"
#include "SHPViewerStudyView.h"
#include <filesystem>
#include <limits>
#include <glm/gtc/type_ptr.hpp>
#include <imm.h>
#pragma comment(lib, "imm32.lib")

#include "TimeDebug.h"
#include "AppConfig.h"
#include "PerfStats.h"
#include "Geo/GeoProjection.h"

#ifdef _DEBUG
#define new DEBUG_NEW
#endif

IMPLEMENT_DYNCREATE(CSHPViewerStudyView, CView)

BEGIN_MESSAGE_MAP(CSHPViewerStudyView, CView)
	ON_WM_CREATE()		// OnCreate
	ON_WM_TIMER()		// OnTimer
	ON_WM_SIZE()		// OnSize
	ON_WM_ERASEBKGND()	// OnEraseBkgnd
	ON_WM_DESTROY()		// OnDestroy
	ON_WM_LBUTTONDOWN()	// OnLButtonDown
	ON_WM_LBUTTONUP()	// OnLButtonUp
	ON_WM_RBUTTONDOWN()	// OnRButtonDown
	ON_WM_RBUTTONUP()	// OnRButtonUp
	ON_WM_MOUSEMOVE()	// OnMouseMove
	ON_WM_MOUSEWHEEL()	// OnMouseWheel
	ON_WM_KEYDOWN()		// OnKeyDown
	ON_WM_KEYUP()		// OnKeyUp
	ON_WM_KILLFOCUS()	// OnKillFocus
	ON_WM_CAPTURECHANGED()	// OnCaptureChanged
	ON_WM_MOUSELEAVE()	// OnMouseLeave
	ON_WM_LBUTTONDBLCLK()	// OnLButtonDblClk
	ON_WM_RBUTTONDBLCLK()	// OnRButtonDblClk
	ON_WM_DROPFILES()	// OnDropFiles
	ON_COMMAND(ID_FILE_OPEN,        &CSHPViewerStudyView::OnFileOpenShp)   // Ctrl+O
	ON_COMMAND(ID_FILE_SAVE,        &CSHPViewerStudyView::OnFileSaveLayer) // Ctrl+S
	ON_COMMAND(ID_FILE_OPEN_FOLDER, &CSHPViewerStudyView::OnFileOpenFolder)
END_MESSAGE_MAP()


// 뷰와 연결되어 있는 Doc의 포인터 얻어오는 함수
CSHPViewerStudyDoc* CSHPViewerStudyView::GetDocument() const
{
	ASSERT(m_pDocument->IsKindOf(RUNTIME_CLASS(CSHPViewerStudyDoc)));
	return (CSHPViewerStudyDoc*)m_pDocument;
}

// 윈도우 스타일 지정
BOOL CSHPViewerStudyView::PreCreateWindow(CREATESTRUCT& cs)
{
	cs.style |= WS_CLIPCHILDREN;
	return CView::PreCreateWindow(cs);
}

// CSHPViewerStudyView 그리기
void CSHPViewerStudyView::OnDraw(CDC* pDc)
{
	CSHPViewerStudyDoc* pDoc = GetDocument();
	ASSERT_VALID(pDoc);
	if (!pDoc) return;

	if (m_isWorldMode) {
		if (m_world.GetScene().NeedRedraw()) RenderWorld();
		return;
	}
	m_layerManager.Render(m_camera, m_uiSize, m_hitPoint);
}

// WM_CREATE 시 호출, 초기 설정
int CSHPViewerStudyView::OnCreate(LPCREATESTRUCT lpCreateStruct)
{
	if (CView::OnCreate(lpCreateStruct) == -1) return -1;
	DragAcceptFiles(TRUE); // 파일 드래그, 드롭 허용
	ImmAssociateContext(m_hWnd, nullptr); // 한글 입력 상태에서도 W, A, S, D가 그대로 들어오게 함

	// 3D 지도 타일이 있으면 3D 지도로 시작하고, 없으면 예전처럼 부산 SHP를 읽는다
	std::wstring tileFile = AppConfig::Get("TileFile", L"TileData\\korea.tiles");
	bool hasTiles = std::filesystem::exists(tileFile) && std::wstring(GetCommandLineW()).find(L"/legacy") == std::wstring::npos;

	// shapefile 파싱
	auto startTime = std::chrono::steady_clock::now();
	if (!hasTiles) {
	std::filesystem::path busanBuildingPath = std::filesystem::current_path() / "Resource" / "ShpFile" / "BusanBuilding" / "F_FAC_BUILDING_26_202606.shp";
	m_shpLoader.Parse(busanBuildingPath, m_layerManager);
	PerfStats::Get().AddLoadTime("building SHP", startTime);
	startTime = std::chrono::steady_clock::now();
	std::filesystem::path busanContourPath  = std::filesystem::current_path() / "Resource" / "ShpFile" / "BusanContour"  / "N3L_F0010000_26.shp";
	m_shpLoader.Parse(busanContourPath, m_layerManager);
	PerfStats::Get().AddLoadTime("contour SHP", startTime);
	} // if (!hasTiles)

	// UI 패널 생성
	CRect rect;
	GetClientRect(&rect);
	m_panelLeft.Create (this, ID_PANNEL_LEFT_BACKGROUND,  rect);
	m_panelRight.Create(this, ID_PANNEL_RIGHT_BACKGROUND, rect);

	LinkCallbacksToUI(); // 콜백 연결 (View 멤버에 접근)
	
	// 카메라 초기화, UI 패널 부분 남기기
	BoundingBox startBox;
	if (!m_layerManager.m_layers.empty()) startBox = m_layerManager.m_layers.back()->m_boundingBox;
	else { // 읽은 SHP가 없으면 부산 둘레
		startBox.minX = 370000.0;
		startBox.minY = 270000.0;
		startBox.maxX = 410000.0;
		startBox.maxY = 310000.0;
	}
	m_camera.Init(startBox, rect.Width() - m_panelLeft.GetWidth(), rect.Height());
	m_hitPoint = glm::dvec3(startBox.GetCenter(), 0.0); // 첫 피킹 전 기준 위치

	// 렌더 초기화
	startTime = std::chrono::steady_clock::now();
	if (!m_layerManager.InitRenderer(m_hWnd, &m_uiState))                 return -1;
	if (!m_layerManager.InitMap(AppConfig::GetVWorldKey()))               return -1;

	PerfStats::Get().AddLoadTime("mesh + GPU upload", startTime);

	// 3D 지도 초기화
	if (hasTiles) {
		startTime = std::chrono::steady_clock::now();
		if (m_world.Initialize(tileFile, AppConfig::Get("WorldFile", L"TileData\\world.tiles"), AppConfig::GetVWorldKey(), AppConfig::Get("ShpFolder"))) {
			// 클릭은 콘텐츠, 재는 도구 차례로 쓰고 둘 다 쓰지 않으면 건물 정보 표시
			m_world.m_onMouse = [this](const MouseEvent& mouse) { return m_content.OnMouse(mouse); };
			m_world.m_onPanel = [this](int32_t id) { m_content.OnPanel(id); };
			m_world.m_onClick = [this](const World::PickResult& pick) { if (!m_content.OnClick(pick) && !m_measure.OnClick(pick)) ShowPickedInfo(pick); };
			AddConfigLayers();
			m_panelLeft.SelectTab(3); // 3D 지도 탭
			SetWorldMode(true);
		}
		else if (InspectRunner::HasFlag(GetCommandLineW())) _exit(3); // 검사 중에는 창을 띄워 멈추지 않고 끝냄
		else AfxMessageBox(_T("3D 지도를 시작하지 못했습니다. TileData\\viewer.log를 확인하세요."));
		PerfStats::Get().AddLoadTime("3D map", startTime);
	}

	m_panelLeft.m_pageControl.RefreshLayerList(m_layerManager);
	StartInspect();

	m_lastTime = std::chrono::steady_clock::now();
	SetTimer(1, 8, nullptr); // 8ms마다 WM_TIMER -> OnTimer함수 호출
	return 0;
}

void CSHPViewerStudyView::UpdateViewport(int32_t clientWidth, int32_t clientHeight)
{
	if (clientWidth <= 0 || clientHeight <= 0) return; // 최소화 방어

	m_uiSize.SetSize(clientWidth, clientHeight); // 새로 변경된 화면 크기 정보 갱신
	m_panelLeft.Resize();  // 왼쪽   패널 갱신
	m_panelRight.Resize(); // 오른쪽 패널 갱신
	m_uiSize.isFontChanged = false;

	// 가운데 렌더링 영역 사이즈, 카메라 종횡비 재지정
	m_camera.UpdateAspect(m_uiSize.clientWidth - m_uiSize.panelWidth, m_uiSize.clientHeight);
	m_layerManager.Resize(m_uiSize.clientWidth, m_uiSize.clientHeight, m_uiSize.panelWidth);
	if (m_world.IsReady())
		m_world.SetViewport(m_uiSize.panelWidth, m_uiSize.clientWidth - m_uiSize.panelWidth - m_panelRight.GetWidth(), m_uiSize.clientHeight);
}

// UI의 버튼들 상호작용 연결
void CSHPViewerStudyView::LinkCallbacksToUI()
{
	LeftPanelCallbacks callback;
	callback.controlCallbacks.onGotoLayer        = [this](int32_t value) { if (value < 0) return;
		int32_t layerIndex = m_layerManager.m_layerIdToIndex[value];
		m_camera.Init(m_layerManager.m_layers[layerIndex]->m_boundingBox, m_uiSize.clientWidth - m_uiSize.panelWidth, m_uiSize.clientHeight);
		m_layerManager.ReDraw(); SetFocus(); };
	callback.controlCallbacks.onBeforeDeleteLayer = [this](int32_t value) {
		if (m_layerManager.m_editObject.HasUnsavedEdit() && !FinishEdit(true)) return false;
		m_layerManager.m_editObject.CancelEditObject();
		m_layerManager.m_editObject.CancelCreateObject();
		m_uiState.isCreateObjectMode = false;
		return true; };
	callback.controlCallbacks.onDeleteLayer      = [this](int32_t value) { m_panelLeft.m_pageControl.RefreshLayerList(m_layerManager); m_layerManager.ReDraw(); SetFocus(); };
	callback.controlCallbacks.onSaveLayer        = [this](int32_t value) { OnFileSaveLayer(); };

	callback.visibilityCallbacks.onObjectMBR     = [this](bool value) { m_uiState.isShowObjectMBR   = value; m_layerManager.ReDraw(); SetFocus(); };
	callback.visibilityCallbacks.onNodeMBR       = [this](bool value) { m_uiState.isShowNodeMBR     = value; m_layerManager.ReDraw(); SetFocus(); };
	callback.visibilityCallbacks.onLevelColor    = [this](bool value) { m_uiState.isShowLevelColor  = value; m_layerManager.ApplyObjectColorWithLevel(); m_layerManager.ReDraw(); SetFocus(); };
	callback.visibilityCallbacks.onFrustumView   = [this](bool value) { m_uiState.isShowFrustumView = value; m_layerManager.SetDrawFrustum(!value);      m_layerManager.ReDraw(); SetFocus(); };
	callback.visibilityCallbacks.onFakeObject    = [this](bool value) { m_uiState.isShowFakeObject  = value; m_layerManager.ReDraw(); SetFocus(); };
	callback.visibilityCallbacks.onBuilding      = [this](bool value) { m_uiState.isShowBuilding    = value; m_layerManager.ReDraw(); SetFocus(); };
	callback.visibilityCallbacks.onMap           = [this](bool value) { m_uiState.isShowMap         = value; m_layerManager.ReDraw(); SetFocus(); };
	callback.visibilityCallbacks.onViewRange     = [this](int32_t value) { m_camera.SetViewRange(value);     m_layerManager.ReDraw(); SetFocus(); };

	callback.pickingCallbacks.onPicking          = [this](bool value) { m_uiState.isPickingMode     = value; if (!value) m_panelRight.Show(false);       m_layerManager.ReDraw(); SetFocus(); };
	callback.pickingCallbacks.onThirdMode        = [this](bool value) { m_uiState.isCameraThirdMode = value; SetFocus(); };
	callback.pickingCallbacks.onEditObjectMode   = [this](bool value) { if (value) m_uiState.isPickingMode = false; else FinishEdit(false); m_uiState.isEditObjectMode  = value; m_layerManager.ReDraw(); SetFocus(); };
	callback.pickingCallbacks.onEditObjectSave   = [this](bool value) { m_layerManager.m_editObject.SaveEditObject(m_layerManager.m_layers); m_layerManager.ReDraw(); SetFocus(); };
	callback.pickingCallbacks.onEditObjectCancle = [this](bool value) { m_layerManager.m_editObject.CancelEditObject();                      m_layerManager.ReDraw(); SetFocus(); };
	callback.pickingCallbacks.onCreateCircle     = [this](bool value) { if (!FinishEdit(true)) return; m_uiState.isCreateObjectMode = true; m_layerManager.m_editObject.CreateObject(1, m_layerManager.m_layers, m_layerManager.m_hitLayerId, PickingObj(m_mouseClientPos)); m_layerManager.ReDraw(); SetFocus(); };
	callback.pickingCallbacks.onCreateRectangle  = [this](bool value) { if (!FinishEdit(true)) return; m_uiState.isCreateObjectMode = true; m_layerManager.m_editObject.CreateObject(2, m_layerManager.m_layers, m_layerManager.m_hitLayerId, PickingObj(m_mouseClientPos)); m_layerManager.ReDraw(); SetFocus(); };
	callback.pickingCallbacks.onCreateTriangle   = [this](bool value) { if (!FinishEdit(true)) return; m_uiState.isCreateObjectMode = true; m_layerManager.m_editObject.CreateObject(3, m_layerManager.m_layers, m_layerManager.m_hitLayerId, PickingObj(m_mouseClientPos)); m_layerManager.ReDraw(); SetFocus(); };
	callback.pickingCallbacks.onDeleteObject     = [this](bool value) { if (!ConfirmDeleteObject()) return; m_layerManager.m_editObject.DeleteObject(m_layerManager.m_layers); m_layerManager.ReDraw(); SetFocus(); };

	callback.worldCallbacks.onChange = [this](int32_t id, int32_t value) {
		OnWorldControl(id, value);
		if (id != CWorldPage::Hour && id != CWorldPage::Date) SetFocus(); // 슬라이더는 이어서 움직일 수 있게 초점을 둠
	};
	callback.worldCallbacks.onLayerShow = [this](int32_t index, bool isShown, bool isTogether) {
		World::MapLayers& layers = m_world.GetScene().GetSettings().layers;
		const std::string id = GetLayerId(index);
		if (isShown && !isTogether) layers.Choose(id);
		else layers.Show(id, isShown);
		m_world.GetScene().ApplySettings();
		UpdateWorldPage();
		SetFocus();
	};
	callback.worldCallbacks.onLayerMove = [this](int32_t index, int32_t steps) {
		m_world.GetScene().GetSettings().layers.Move(GetLayerId(index), steps);
		m_world.GetScene().ApplySettings();
		UpdateWorldPage();
		SetFocus();
	};
	callback.worldCallbacks.onLayerOpacity = [this](int32_t index, int32_t percent) {
		m_world.GetScene().GetSettings().layers.SetOpacity(GetLayerId(index), percent / 100.0f);
		m_world.GetScene().ApplySettings();
		UpdateWorldPage();
	};
	callback.worldCallbacks.onEarthShow = [this](int32_t index, bool isShown) { ShowEarth(index, isShown); SetFocus(); };
	callback.contentCallbacks.onStart  = [this](int32_t index, const std::vector<int32_t>& choices) { StartContent(index, choices); SetFocus(); };
	callback.contentCallbacks.onStop   = [this] { StartContent(-1); SetFocus(); };
	callback.contentCallbacks.onButton = [this](int32_t index) { m_content.OnButton(index); SetFocus(); };

	// 콘텐츠와 재는 도구가 보내는 글, 단추
	m_content.m_onMessage = [this](const std::wstring& text) {
		m_panelLeft.m_pageContent.SetMessage(text);
		if (m_inspect.IsActive()) World::Log("content: " + std::string(CW2A(text.c_str(), CP_UTF8)));
	};
	m_measure.m_onResult = [this](const CString& text) { ShowResult(text); };
	m_content.m_onStop = [this] {
		m_panelLeft.m_pageContent.SetRunning(false);
		if (m_world.IsReady()) UpdateWorldPage();
	};
	m_content.m_onButtons = [this](const std::vector<std::wstring>& names) { m_panelLeft.m_pageContent.SetButtons(names); };

	// 콘텐츠 목록 채우기
	std::vector<CContentPage::Row> contentRows;
	for (const ContentInfo& info : GetContentList()) {
		CContentPage::Row row{ info.name };
		for (const ContentOption& option : info.options) {
			row.options.push_back({ {}, option.choice });
			for (const std::wstring& choice : option.choices) row.options.back().choices.push_back(option.name + L": " + choice);
		}
		contentRows.push_back(std::move(row));
	}
	m_panelLeft.m_pageContent.SetList(std::move(contentRows));

	callback.onWorldMode = [this](bool value) { SetWorldMode(value); SetFocus(); };
	m_panelLeft.SetCallbacks(callback);
}

// WM_SIZE 시 호출, 화면 사이즈 변화 시
void CSHPViewerStudyView::OnSize(UINT nType, int clientWidth, int clientHeight)
{
	CView::OnSize(nType, clientWidth, clientHeight);
	UpdateViewport(clientWidth, clientHeight);
}

// WM_DESTROY 시 호출
void CSHPViewerStudyView::OnDestroy()
{
	if (m_converter) CloseHandle(m_converter); // 변환은 끝까지 진행됨
	m_content.m_onStop   = nullptr; // 창이 없어지는 중이라 화면을 고칠 필요가 없음
	m_measure.m_onResult = nullptr;
	KillTimer(1); // SetTimer로 생성한 타이머(현재 OnTimer 반복 실행 중) 제거
	m_content.Stop();
	m_world.Shutdown(); // GL 컨텍스트가 살아 있을 때 먼저 정리
	m_layerManager.Shutdown();
	CView::OnDestroy();
}

// 배경 지우기 제거
BOOL CSHPViewerStudyView::OnEraseBkgnd(CDC* pDC)
{
	return false;
}

// WM_TIMER 시 호출, 타이머에 따라 주기적으로 호출
void CSHPViewerStudyView::OnTimer(UINT_PTR nIDEvent)
{
	// 메뉴를 열거나 창을 끌면 DrawNextFrame이 불리지 않으므로 잠시 멈추면 타이머가 다시 맡음
	bool isIdleDrawing = m_isIdleDrawing && std::chrono::steady_clock::now() - m_lastTime < std::chrono::milliseconds(50);
	if (!isIdleDrawing) {
		m_isIdleDrawing = false;
		GUITHREADINFO guiInfo{ sizeof(guiInfo) }; // 메뉴가 열려 있으면 키를 뗀 것이 이 창에 오지 않음
		if (GetGUIThreadInfo(GetCurrentThreadId(), &guiInfo) && (guiInfo.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE))) {
			m_keyState = KeyState();
			m_content.ReleaseKeys();
		}
		UpdateFrame();
		Invalidate(FALSE); // 배경을 흰색으로 지우지 않고 다시 그리기 WM_PAINT -> OnDraw
	}
	CView::OnTimer(nIDEvent);
}

// 8ms 타이머는 간격이 고르지 않아 움직임이 끊겨 보인다. 콘텐츠 실행 중에는 그리자마자 다음 화면을 그리고, 간격은 모니터 주기에 맞춘다
bool CSHPViewerStudyView::DrawNextFrame()
{
	m_isIdleDrawing = false;
	if (!m_isWorldMode || !m_content.IsRunning() || GetParentFrame()->IsIconic()) return false;
	if (std::chrono::steady_clock::now() - m_lastTime < std::chrono::milliseconds(2)) return false; // 모니터 주기를 기다리지 않는 상태면 타이머에 맡김
	UpdateFrame();
	if (!m_isWorldMode || !m_world.GetScene().NeedRedraw()) return false;
	RenderWorld();
	m_isIdleDrawing = true;
	return true;
}

// 한 프레임의 입력·콘텐츠·안내문 갱신
void CSHPViewerStudyView::UpdateFrame()
{
	// deltaTime, fps 계산
	std::chrono::steady_clock::time_point currentTime = std::chrono::steady_clock::now();
	std::chrono::duration<float>          deltaTime   = currentTime - m_lastTime;
	m_lastTime        = currentTime;
	m_deltaTimeStack += deltaTime.count();
	CheckRebuild();
	m_frameCount++;

	
	// 클릭하지 않아도 마우스가 위치해 있는 곳의 객체 피킹
	m_pickingUpdateTimeStack += deltaTime.count();
	if (!m_isWorldMode && (m_uiState.isPickingMode && m_isUpdatePicking && m_pickingUpdateTimeStack > m_pickingUpdatePeriod || m_uiState.isCreateObjectMode)) {
		m_pickingUpdateTimeStack = 0.0;
		m_isUpdatePicking = false;
		glm::dvec3 pickingPos = PickingObj(m_mouseClientPos);
		if (m_uiState.isCreateObjectMode) m_layerManager.m_editObject.UpdateCreateObject(pickingPos);
	}
	
	// m_updatePeriod 주기마다 1번씩 갱신 (ui 정보 출력)
	if (m_deltaTimeStack > m_updatePeriod) {
		float fps        = (float)m_frameCount / m_deltaTimeStack; // 평균 fps 계산
		m_deltaTimeStack = 0.0f;
		m_frameCount     = 0;

		int32_t totalObjCount = 0, renderObjCount = 0, fakeObjCount = 0;
		m_layerManager.CountObject(totalObjCount, renderObjCount, fakeObjCount);
		m_panelLeft.UpdateInfo(fps, totalObjCount, renderObjCount, fakeObjCount, static_cast<int32_t>(m_camera.transform.position.z));
		m_panelLeft.UpdatePickingInfo(m_hitPoint);

		// 제목 표시줄에 그리기 비용 표시
		const PerfStats& stats = PerfStats::Get();
		CString title;
		title.Format(_T("SHP Viewer  |  CPU %.1f ms  GPU %.1f ms  |  드로우 콜 %d  삼각형 %.2f백만  |  타일 메모리 %.0f MB"),
			stats.m_cpuMs, stats.m_gpuMs, stats.m_lastDrawCalls, stats.m_lastTriangles / 1.0e6, stats.m_tileMemoryBytes / 1048576.0);
		if (CWnd* frame = GetParentFrame()) frame->SetWindowText(title);
		if (m_isWorldMode) UpdateWorldInfo(fps);
	}

	m_inspect.Tick();
	if (m_isWorldMode) {
		m_world.UpdateKeys(m_keyState, deltaTime.count());
		m_content.Update(deltaTime.count());
	}
	else InputKey(deltaTime.count()); // 키보드 입력
}


#pragma region 마우스 이벤트 & 피킹

// 마우스 좌클릭 누르기
void CSHPViewerStudyView::OnLButtonDown(UINT nFlags, CPoint point)
{
	if (IsInUIPanel(point))  return; // UI 패널 위에서는 카메라가 반응하지 않도록 차단
	if (m_isWorldMode) {
		SetCapture(); // 콘텐츠가 알림 창을 띄우면 놓치므로 먼저 부름
		SetFocus();
		m_world.OnButtonDown(true, point);
		return;
	}
	//if (m_uiState.isPickingMode)     { PickingObj(point); m_panelLeft.UpdatePickingInfo(m_hitPoint); } // 피킹 모드
	if (m_uiState.isEditObjectMode && !m_uiState.isCreateObjectMode && !SelectEditObject(point)) return; // 객체 편집 모드
	if (m_uiState.isCameraThirdMode) { // 3인칭 카메라 조작 모드
		glm::dvec3 hit = ClientToWorldPos(point);
		if (std::isfinite(hit.x) && std::isfinite(hit.y)) { // nan 체크
			m_hitPoint = hit;
			m_camera.m_thirdMovePos = m_camera.transform.position;
		}
	}
	if (m_uiState.isCreateObjectMode) {
		m_uiState.isCreateObjectMode = false;
		m_layerManager.m_editObject.SaveCreateObject(m_layerManager.m_layers);
	}

	m_isLButtonDragging = true;
	m_mouseClientPos = point;
	SetCapture(); // 마우스가 창 밖으로 나가도 추적
	SetFocus();
	CView::OnLButtonDown(nFlags, point);
}

// 마우스 좌클릭 떼기
void CSHPViewerStudyView::OnLButtonUp(UINT nFlags, CPoint point)
{
	if (m_isWorldMode) {
		m_world.OnButtonUp(true, point);
		if (!m_world.IsDragging()) ReleaseCapture();
		return;
	}
	m_isLButtonDragging = false;
	ReleaseCapture(); // SetCapture() 끊기
	CView::OnLButtonUp(nFlags, point);
}

// 마우스 우클릭 누르기
void CSHPViewerStudyView::OnRButtonDown(UINT nFlags, CPoint point)
{
	if (IsInUIPanel(point))  return;
	if (m_isWorldMode) {
		SetCapture();
		SetFocus();
		m_world.OnButtonDown(false, point);
		return;
	}
	if (m_uiState.isCameraThirdMode) {
		glm::dvec3 hit = ClientToWorldPos(point);
		if (std::isfinite(hit.x) && std::isfinite(hit.y)) m_hitPoint = hit;
	}

	m_isRButtonDragging = true;
	m_mouseClientPos = point;
	SetCapture(); // 마우스가 창 밖으로 나가도 추적
	CView::OnRButtonDown(nFlags, point);
}

// 마우스 우클릭 떼기
void CSHPViewerStudyView::OnRButtonUp(UINT nFlags, CPoint point)
{
	if (m_isWorldMode) {
		m_world.OnButtonUp(false, point);
		if (!m_world.IsDragging()) ReleaseCapture();
		return;
	}
	m_isRButtonDragging = false;
	ReleaseCapture(); // SetCapture() 끊기
	CView::OnRButtonUp(nFlags, point);
}

// 마우스 이동
void CSHPViewerStudyView::OnMouseMove(UINT nFlags, CPoint point)
{
	if (m_isWorldMode) {
		TRACKMOUSEEVENT leave{ sizeof(leave), TME_LEAVE, m_hWnd, 0 }; // 지도 밖으로 나가면 OnMouseLeave
		TrackMouseEvent(&leave);
		m_world.OnMouseMove(point);
		return;
	}
	//PickingObj(point); // 마우스 이동 시에도 피킹 체크
	if (!m_isLButtonDragging && !m_isRButtonDragging) { 
		if (!m_isUpdatePicking) { m_mouseClientPos = point; m_isUpdatePicking = true; }
		return;
	}

	// 화면 픽셀 이동량 -> 세계 좌표 이동량으로 변환
	CPoint mouseDelta = point - m_mouseClientPos;
	m_mouseClientPos  = point;

	if (m_isLButtonDragging) { // 좌클릭
		if (m_uiState.isCameraThirdMode) { // 3인칭 이동
			m_camera.transform.position = m_camera.m_thirdMovePos;
			m_camera.UpdateMatrix();

			glm::dvec3 hit = ClientToWorldPos(point);
			if (!std::isfinite(hit.x) || !std::isfinite(hit.y)) return; // nan이면 이동 안 함
			glm::dvec3 deltaPos = m_hitPoint - hit;
			m_camera.transform.position += deltaPos;
			m_camera.UpdateMatrix();
		}
		else m_camera.MoveLocal(static_cast<float>(mouseDelta.x), static_cast<float>(mouseDelta.y)); // 1인칭 이동
		m_layerManager.ReDraw();
	}
	if (m_isRButtonDragging) { // 우클릭
		if (m_uiState.isCameraThirdMode) m_camera.RotateThird(static_cast<float>(mouseDelta.x), static_cast<float>(mouseDelta.y), 0.0f, m_hitPoint); // 3인칭 회전
		else                             m_camera.RotateFirst(static_cast<float>(mouseDelta.x), static_cast<float>(mouseDelta.y), 0.0f);             // 1인칭 회전
		m_layerManager.ReDraw();
	}
}

// 마우스 휠
BOOL CSHPViewerStudyView::OnMouseWheel(UINT nFlags, short zDelta, CPoint point)
{
	// 휠은 화면 좌표가 아닌 스크린 좌표 -> 클라이언트 좌표 변환 후 판정
	ScreenToClient(&point);
	if (IsInUIPanel(point)) return CView::OnMouseWheel(nFlags, zDelta, point);

	double factor = static_cast<double>(zDelta) / WHEEL_DELTA; // 일반 휠 한 칸 = 1.0, 터치패드는 움직인 만큼
	if (m_isWorldMode) { m_world.OnWheel(factor, point); return TRUE; }

	if (m_uiState.isCameraThirdMode) {
		glm::dvec3 hit = ClientToWorldPos(point);
		if (std::isfinite(hit.x) && std::isfinite(hit.y)) {
			m_hitPoint = hit;
			m_camera.ZoomThird(factor, m_hitPoint);
		}
	}
	else m_camera.ZoomLocal(factor);
	m_layerManager.ReDraw();

	return TRUE;
}


// 마우스 커서 world 좌표 획득
glm::dvec3 CSHPViewerStudyView::ClientToWorldPos(CPoint clientPos)
{
	glm::dmat4 inverseViewProjection = glm::inverse(m_camera.GetViewProjectionMatrix());

	// NDC 변환 (윈도우 전체를 비율에 맞춰 -1 ~ 1의 범위로 축소, Y축 반전 필수)
	float ndcX = (float)(clientPos.x - m_uiSize.panelWidth) / (m_uiSize.clientWidth - m_uiSize.panelWidth) * 2.0f - 1.0f;
	float ndcY = -((float)clientPos.y / m_uiSize.clientHeight * 2.0f - 1.0f);

	// inverse 변환 후 w로 나누기
	glm::vec4 nearWorld = inverseViewProjection * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
	glm::vec4 farWorld  = inverseViewProjection * glm::vec4(ndcX, ndcY,  1.0f, 1.0f);
	nearWorld /= nearWorld.w;
	farWorld  /= farWorld.w;

	m_rayStart = glm::dvec3(nearWorld);
	m_rayDir   = glm::normalize(glm::dvec3(farWorld) - m_rayStart);

	if (std::abs(m_rayDir.z) < 1e-6) return glm::dvec3(std::numeric_limits<double>::quiet_NaN()); // 수평 방향이면 교차 없음

	// rayOrigin에서 rayDir 방향으로 쏘았을 때 * correctionValue만큼 가면 z = 0에 도달,  origin.z + dir.z * cor = 0 -> cor = -origin.z / dir.z
	double correctionValue = -m_rayStart.z / m_rayDir.z;

	// 교차점이 카메라 뒤에 있으면 유효하지 않음
	if (correctionValue < 0.0) return glm::dvec3(std::numeric_limits<double>::quiet_NaN());

	return m_rayStart + correctionValue * m_rayDir;
}

// 객체 선택 (픽킹)
glm::dvec3 CSHPViewerStudyView::PickingObj(CPoint clientPos)
{
	glm::dvec3 hit = ClientToWorldPos(clientPos);
	if (std::isfinite(hit.x) && std::isfinite(hit.y)) m_hitPoint = hit; // 하늘을 가리키면(nan) 이전 위치 유지
	glm::dvec3 pickingPos = m_layerManager.Picking(m_rayStart, m_rayDir, m_panelRight);

	// 가리키는 객체가 바뀌었거나, 생성 중인 객체가 커서를 따라다닐 때만 다시 그리기
	bool isHoverChanged = m_layerManager.SetHoverObject();
	if (isHoverChanged || m_uiState.isCreateObjectMode) m_layerManager.ReDraw();

	return (pickingPos == glm::dvec3()) ? m_hitPoint : pickingPos;
}

// 편집할 객체 선택, 편집 중이던 변경사항이 있으면 먼저 확인. false면 클릭 처리 중단
bool CSHPViewerStudyView::SelectEditObject(CPoint clientPos)
{
	EditObject& editObject = m_layerManager.m_editObject;
	bool hasChanges = editObject.HasUnsavedEdit();

	PickingObj(clientPos);
	if (hasChanges && !editObject.IsEditTargetPicked()) {
		if (FinishEdit(true)) m_panelRight.Show(false);
		else { // 취소 -> 하던 편집 계속, 정보 패널도 편집 중인 객체로 되돌리기
			editObject.RestoreEditTarget();
			Layer* layer = m_layerManager.GetLayerById(m_layerManager.m_pickingLayerId);
			if (layer) m_panelRight.SetPickingInfo(layer->m_dbfTable.PrintAttribute(m_layerManager.m_pickingObjectId));
		}
		m_layerManager.ReDraw();
		return false; // 확인 창이 마우스 떼기를 가져가므로 드래그를 시작하지 않음
	}
	if (!editObject.IsEditTargetPicked()) editObject.SetIsEditting(false);

	m_panelLeft.UpdatePickingInfo(m_hitPoint);
	editObject.SetEditObject(m_layerManager.m_layers);
	m_layerManager.ReDraw();
	return true;
}

// 진행 중인 편집을 저장하거나 버리고 끝내기. 사용자가 취소하면 false
bool CSHPViewerStudyView::FinishEdit(bool canCancel)
{
	EditObject& editObject = m_layerManager.m_editObject;
	if (editObject.HasUnsavedEdit()) {
		int result = AfxMessageBox(_T("편집 중인 객체에 저장하지 않은 변경사항이 있습니다.\n저장하시겠습니까?"),
			(canCancel ? MB_YESNOCANCEL : MB_YESNO) | MB_ICONWARNING);
		if (result == IDCANCEL) return false;
		if (result == IDYES) { editObject.SaveEditObject(m_layerManager.m_layers); return true; }
	}
	editObject.CancelEditObject();
	return true;
}

// 객체 삭제 확인
bool CSHPViewerStudyView::ConfirmDeleteObject()
{
	if (!m_layerManager.m_editObject.HasPickedObject()) return false;
	return AfxMessageBox(_T("선택한 객체를 삭제하시겠습니까?"), MB_YESNO | MB_ICONWARNING) == IDYES;
}
#pragma endregion

#pragma region 키보드 이벤트

// 슬라이더나 목록에 초점이 있어도 Esc로 재기를 끝낼 수 있게 함
BOOL CSHPViewerStudyView::PreTranslateMessage(MSG* message)
{
	if (message->message == WM_KEYDOWN && message->wParam == VK_ESCAPE && message->hwnd != m_hWnd &&
		m_isWorldMode && m_measure.GetCurrent() != MeasureTool::Kind::None) {
		SetFocus();
		OnKeyDown(VK_ESCAPE, 1, 0);
		return TRUE;
	}
	if (message->message == WM_SYSKEYUP && message->hwnd == m_hWnd) OnKeyUp(static_cast<UINT>(message->wParam), 1, 0); // Alt를 누른 채 뗀 키
	return CView::PreTranslateMessage(message);
}

// 키보트 키 누르기
void CSHPViewerStudyView::OnKeyDown(UINT nChar, UINT nRepCnt, UINT nFlags)
{
	if (m_isWorldMode) m_content.OnKey(static_cast<int32_t>(nChar), true);
	switch (nChar)
	{
	case VK_ESCAPE: // 재기를 끝냄, 객체 생성 취소
		if (m_isWorldMode && m_measure.GetCurrent() != MeasureTool::Kind::None) {
			m_measure.Start(MeasureTool::Kind::None);
			UpdateWorldPage();
		}
		if (m_uiState.isCreateObjectMode) {
			m_uiState.isCreateObjectMode = false;
			m_layerManager.m_editObject.CancelCreateObject();
			m_layerManager.ReDraw();
		}
		break;

	case 'W': m_keyState.keyW = true; break; // 로컬 이동
	case 'A': m_keyState.keyA = true; break;
	case 'S': m_keyState.keyS = true; break;
	case 'D': m_keyState.keyD = true; break;

	case 'R': m_keyState.keyR = true; break; // 로컬 줌인/줌아웃
	case 'F': m_keyState.keyF = true; break;

	case 'Q': m_keyState.keyQ = true; break; // 로컬 회전
	case 'E': m_keyState.keyE = true; break;

	case VK_UP:    m_keyState.keyUp    = true; break; // 로컬 회전
	case VK_DOWN:  m_keyState.keyDown  = true; break;
	case VK_LEFT:  m_keyState.keyLeft  = true; break;
	case VK_RIGHT: m_keyState.keyRight = true; break;

	case 'I': m_keyState.keyI = true; break; // 월드 이동
	case 'J': m_keyState.keyJ = true; break;
	case 'K': m_keyState.keyK = true; break;
	case 'L': m_keyState.keyL = true; break;

	case 'U': m_keyState.keyU = true; break; // 월드 줌인/줌아웃
	case 'O': m_keyState.keyO = true; break;

	case VK_NUMPAD7: m_keyState.numPad7 = true; break; // 월드 회전
	case VK_NUMPAD9: m_keyState.numPad9 = true; break;

	case VK_NUMPAD8: m_keyState.numPad8 = true; break; // 월드 회전
	case VK_NUMPAD5: m_keyState.numPad5 = true; break;
	case VK_NUMPAD4: m_keyState.numPad4 = true; break;
	case VK_NUMPAD6: m_keyState.numPad6 = true; break;

		// 테스트용
	case '1': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(100000.0); break;
	case '2': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(50000.0); break;
	case '3': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(20000.0); break;
	case '4': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(17500.0); break;
	case '5': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(15000.0); break;
	case '6': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(12500.0); break;
	case '7': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(10000.0); break;
	case '8': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(7500.0);  break;
	case '9': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(5000.0);  break;
	case '0': if (m_isWorldMode) break; if (!m_autoPanning) TestTimeAboutAltitude(2500.0);  break;
	}

	CView::OnKeyDown(nChar, nRepCnt, nFlags);
}

// 키 입력 (눌린 후 ~ 뗴기 전)
void CSHPViewerStudyView::InputKey(float deltaTime)
{
	double moveSpeed   = 300.0 * deltaTime;
	double rotateSpeed = 900.0 * deltaTime;
	glm::dvec3 transformDelta = { 0.0, 0.0, 0.0 };
	bool   reDraw = false;
	double speedPerHeight = abs(m_camera.transform.position.z) * m_camera.moveSpeedCorrection;
	if (speedPerHeight < 1.0f) speedPerHeight = 1.0f;
	
	if (m_uiState.isEditObjectMode) { // 객체 편집 모드
		// WASD (객체 이동)
		if (m_keyState.keyW) transformDelta.y += moveSpeed;
		if (m_keyState.keyS) transformDelta.y -= moveSpeed;
		if (m_keyState.keyA) transformDelta.x -= moveSpeed;
		if (m_keyState.keyD) transformDelta.x += moveSpeed;
		if (m_keyState.keyR) transformDelta.z += moveSpeed;
		if (m_keyState.keyF) transformDelta.z -= moveSpeed;
		if (transformDelta.x != 0.0 || transformDelta.y != 0.0 || transformDelta.z != 0.0) {
			transformDelta *= speedPerHeight;
			m_layerManager.m_editObject.MoveObject(transformDelta);
			reDraw = true;
		}
	}
	else { // 카메라 이동
		// WASD (로컬 좌표 이동)
		if (m_keyState.keyW) transformDelta.y += moveSpeed;
		if (m_keyState.keyS) transformDelta.y -= moveSpeed;
		if (m_keyState.keyA) transformDelta.x += moveSpeed;
		if (m_keyState.keyD) transformDelta.x -= moveSpeed;
		if (transformDelta.x != 0.0f || transformDelta.y != 0.0f) { 
			m_camera.MoveLocal(transformDelta.x, transformDelta.y); 
			reDraw = true;
		}

		// IJKL (월드 좌표 이동)
		transformDelta = { 0.0, 0.0, 0.0 };
		if (m_keyState.keyI) transformDelta.y += moveSpeed;
		if (m_keyState.keyK) transformDelta.y -= moveSpeed;
		if (m_keyState.keyJ) transformDelta.x += moveSpeed;
		if (m_keyState.keyL) transformDelta.x -= moveSpeed;
		if (transformDelta.x != 0.0f || transformDelta.y != 0.0f) { 
			m_camera.MoveWorld(transformDelta.x, transformDelta.y); 
			reDraw = true;
		}

		// RF (로컬 좌표 줌)
		if (m_keyState.keyR) m_camera.ZoomLocal(1.0);
		if (m_keyState.keyF) m_camera.ZoomLocal(-1.0);
	}
	
	// UO (월드 좌표 줌)
	if (m_keyState.keyU) m_camera.ZoomWorld(1.0);
	if (m_keyState.keyO) m_camera.ZoomWorld(-1.0);


	// QE, 방향키 (로컬 회전)
	double rotX = 0.0f, rotY = 0.0f, rotZ = 0.0f;
	if (m_keyState.keyE)	 rotZ -= rotateSpeed;
	if (m_keyState.keyQ)	 rotZ += rotateSpeed;
	if (m_keyState.keyLeft)  rotX -= rotateSpeed;
	if (m_keyState.keyRight) rotX += rotateSpeed;
	if (m_keyState.keyUp)    rotY -= rotateSpeed;
	if (m_keyState.keyDown)  rotY += rotateSpeed;
	if (rotX != 0.0f || rotY != 0.0f || rotZ != 0.0f) {
		if (m_uiState.isEditObjectMode) {
			transformDelta = { rotX, rotY, -rotZ };
			m_layerManager.m_editObject.RotateObject(transformDelta);
			reDraw = true;
		}
		else {
			m_camera.RotateLocal(rotX, rotY, rotZ);
			reDraw = true;
		}
	}

	// 숫자패드 (월드 회전, 객체 편집 시 스케일)
	rotX = rotY = rotZ = 0.0f;
	if (m_keyState.numPad9)  rotZ -= rotateSpeed;
	if (m_keyState.numPad7)	 rotZ += rotateSpeed;
	if (m_keyState.numPad4)  rotX -= rotateSpeed;
	if (m_keyState.numPad6)  rotX += rotateSpeed;
	if (m_keyState.numPad8)  rotY -= rotateSpeed;
	if (m_keyState.numPad5)  rotY += rotateSpeed;
	if (rotX != 0.0f || rotY != 0.0f || rotZ != 0.0f) {
		if (m_uiState.isEditObjectMode) { 
			transformDelta = { rotX, -rotY, -rotZ }; 
			transformDelta *= speedPerHeight;
			m_layerManager.m_editObject.ScaleObject(transformDelta);
			reDraw = true;
		}
		else {
			m_camera.RotateWorld(rotX, rotY, rotZ);
			reDraw = true;
		}
	}

	if (reDraw) m_layerManager.ReDraw();
}

// 키보드 키 떼기
void CSHPViewerStudyView::OnKeyUp(UINT nChar, UINT nRepCnt, UINT nFlags)
{
	m_content.OnKey(static_cast<int32_t>(nChar), false);
	switch (nChar)
	{
	case 'W': m_keyState.keyW = false; break; // 로컬 이동
	case 'A': m_keyState.keyA = false; break;
	case 'S': m_keyState.keyS = false; break;
	case 'D': m_keyState.keyD = false; break;

	case 'R': m_keyState.keyR = false; break; // 로컬 줌인/줌아웃
	case 'F': m_keyState.keyF = false; break;

	case 'Q': m_keyState.keyQ = false; break; // 로컬 회전
	case 'E': m_keyState.keyE = false; break;

	case VK_UP:    m_keyState.keyUp    = false; break; // 로컬 회전
	case VK_DOWN:  m_keyState.keyDown  = false; break;
	case VK_LEFT:  m_keyState.keyLeft  = false; break;
	case VK_RIGHT: m_keyState.keyRight = false; break;

	case 'I': m_keyState.keyI = false; break; // 월드 이동
	case 'J': m_keyState.keyJ = false; break;
	case 'K': m_keyState.keyK = false; break;
	case 'L': m_keyState.keyL = false; break;

	case 'U': m_keyState.keyU = false; break; // 월드 줌인/줌아웃
	case 'O': m_keyState.keyO = false; break;

	case VK_NUMPAD7: m_keyState.numPad7 = false; break; // 월드 회전
	case VK_NUMPAD9: m_keyState.numPad9 = false; break;

	case VK_NUMPAD8: m_keyState.numPad8 = false; break; // 월드 회전
	case VK_NUMPAD5: m_keyState.numPad5 = false; break;
	case VK_NUMPAD4: m_keyState.numPad4 = false; break;
	case VK_NUMPAD6: m_keyState.numPad6 = false; break;
	}

	CView::OnKeyUp(nChar, nRepCnt, nFlags);
}

// 다른 창으로 옮기면 눌린 채로 남는 키가 없게 함
void CSHPViewerStudyView::OnKillFocus(CWnd* pNewWnd)
{
	m_keyState = KeyState();
	m_content.ReleaseKeys();
	CView::OnKillFocus(pNewWnd);
}

// 빠르게 두 번 누르면 두 번째 누름은 여기로 옴. 3D 지도에서는 보통 누름과 같게 함
void CSHPViewerStudyView::OnLButtonDblClk(UINT nFlags, CPoint point)
{
	if (m_isWorldMode) OnLButtonDown(nFlags, point);
	else CView::OnLButtonDblClk(nFlags, point);
}

// 오른쪽 버튼을 빠르게 두 번 누름
void CSHPViewerStudyView::OnRButtonDblClk(UINT nFlags, CPoint point)
{
	if (m_isWorldMode) OnRButtonDown(nFlags, point);
	else CView::OnRButtonDblClk(nFlags, point);
}

// 커서가 지도 밖으로 나가면 단추 강조를 없앰
void CSHPViewerStudyView::OnMouseLeave()
{
	if (m_isWorldMode && m_world.IsReady()) m_world.OnLeave();
	CView::OnMouseLeave();
}

// 끌던 중에 마우스를 놓치면 끌기를 끝냄
void CSHPViewerStudyView::OnCaptureChanged(CWnd* pWnd)
{
	if (pWnd != this) {
		m_isLButtonDragging = m_isRButtonDragging = false;
		m_world.OnCancel();
	}
	CView::OnCaptureChanged(pWnd);
}

// 3D 지도와 SHP 편집 화면 전환
void CSHPViewerStudyView::SetWorldMode(bool isWorld)
{
	if (isWorld && !m_world.IsReady()) {
		AfxMessageBox(_T("변환된 타일 파일이 없습니다. TileConverter로 만들거나 Resource\\config.ini의 TileFile을 확인하세요."));
		m_panelLeft.SelectTab(0);
		return;
	}
	if (isWorld == m_isWorldMode) return; // 편집 탭끼리 옮길 때는 그대로
	m_isWorldMode = isWorld;
	m_keyState    = KeyState(); // 눌린 채로 남는 키가 없게 함
	m_panelRight.Show(false);
	UpdateViewport(m_uiSize.clientWidth, m_uiSize.clientHeight);
	if (CFrameWnd* frame = GetParentFrame())
		frame->SetMessageText(!isWorld && m_layerManager.m_layers.empty() ? _T("편집할 SHP 파일을 열어 주세요 (Ctrl+O)") : _T("준비"));

	if (!isWorld) { // 편집 화면에서는 재는 도구와 콘텐츠를 끝냄
		m_measure.Start(MeasureTool::Kind::None);
		StartContent(-1);
		m_layerManager.ReDraw();
		return;
	}
	UpdateWorldPage();
	m_world.GetScene().ReDraw();
}

// 지도 설정을 "3D 지도" 탭의 단추에 반영
void CSHPViewerStudyView::UpdateWorldPage()
{
	const World::WorldSettings& settings = m_world.GetScene().GetSettings();
	CWorldPage& page = m_panelLeft.m_pageWorld;
	page.SetValue(CWorldPage::Globe, settings.isGlobe);
	page.SetValue(CWorldPage::Hour,  static_cast<int32_t>(std::lround(settings.hour * 6.0)));
	page.SetValue(CWorldPage::Date,  settings.dayOfYear);

	// 레이어(위에 놓인 것부터)와 지구 표현
	std::vector<CWorldPage::ListRow> layerRows, earthRows;
	for (auto layer = settings.layers.GetAll().rbegin(); layer != settings.layers.GetAll().rend(); ++layer)
		layerRows.push_back({ layer->name, layer->isShown, layer->kind == World::LayerKind::Image ? static_cast<int32_t>(std::lround(layer->opacity * 100.0f)) : -1 });
	for (const World::EarthFeature& feature : World::kEarthFeatures) earthRows.push_back({ feature.name, settings.*feature.isShown, -1 });
	page.SetLayers(std::move(layerRows));
	page.SetEarth(std::move(earthRows));

	// 건물 색칠과 범례. 높이로 칠할 때 마지막 등급은 빗금으로 표시
	const World::BuildingStyles& styles = m_world.GetScene().GetStyles();
	page.SetValue(CWorldPage::Field, static_cast<int32_t>(styles.GetField()));
	std::vector<CLegend::Row> rows;
	for (const World::BuildingStyles::Class& styleClass : styles.GetClasses())
		rows.push_back({ styleClass.name, RGB(styleClass.color.r, styleClass.color.g, styleClass.color.b), styleClass.isShown,
			styles.GetField() == World::BuildingField::Height && &styleClass == &styles.GetClasses().back() });
	page.SetLegend(std::move(rows));

	page.SetValue(CWorldPage::Measure,  m_measure.GetCurrent() == MeasureTool::Kind::Distance);
	page.SetValue(CWorldPage::Sunlight, m_measure.GetCurrent() == MeasureTool::Kind::Sunlight);
}

// "3D 지도" 탭에서 누른 단추와 움직인 슬라이더를 지도에 적용
void CSHPViewerStudyView::OnWorldControl(int32_t id, int32_t value)
{
	if (!m_world.IsReady()) return;
	World::WorldSettings& settings = m_world.GetScene().GetSettings();
	switch (id) {
	case CWorldPage::Globe:   settings.isGlobe   = value != 0; break;
	case CWorldPage::Hour:    settings.hour      = value / 6.0; break;
	case CWorldPage::Date:    settings.dayOfYear = value; m_measure.OnDateChanged(); break;
	case CWorldPage::Rebuild: StartRebuild(); return;
	case CWorldPage::Field:
		m_world.GetScene().GetStyles().SetField(static_cast<World::BuildingField>(value));
		if (m_world.GetScene().GetStyles().NeedFacts() && m_world.GetShpFolder().empty())
			AfxMessageBox(_T("이 속성은 원본 SHP 폴더의 DBF에 있습니다. config.ini의 ShpFolder를 확인하세요."));
		UpdateWorldPage();
		break;
	case CWorldPage::Legend: // value: 등급 번호 * 2 + 보임 여부
		m_world.GetScene().GetStyles().ShowClass(value / 2, value % 2 != 0);
		UpdateWorldPage();
		break;
	case CWorldPage::HideBuilding: {
		const World::PickResult picked = m_world.GetScene().GetSelected();
		if (!picked.isBuilding) { AfxMessageBox(_T("지도에서 숨길 건물을 먼저 누르세요.")); return; }
		m_world.GetScene().GetStyles().Hide(World::BuildingStyles::GetBuildingId(picked.building));
		m_world.GetScene().Select({});
		if (m_measure.GetCurrent() == MeasureTool::Kind::None) ShowPickedInfo({});
		m_measure.OnBuildingsChanged();
		break;
	}
	case CWorldPage::ShowHidden:
		m_world.GetScene().GetStyles().ShowHidden();
		m_measure.OnBuildingsChanged();
		break;
	case CWorldPage::Measure:
	case CWorldPage::Sunlight:
		if (value && m_content.IsRunning()) AfxMessageBox(_T("콘텐츠를 끝낸 뒤에 잴 수 있습니다."));
		else m_measure.Start(!value ? MeasureTool::Kind::None : id == CWorldPage::Measure ? MeasureTool::Kind::Distance : MeasureTool::Kind::Sunlight);
		UpdateWorldPage();
		break;
	}
	m_world.GetScene().ApplySettings();
}

// 화면 목록에서 위에서부터 센 레이어의 이름. 없으면 빈 글
std::string CSHPViewerStudyView::GetLayerId(int32_t index)
{
	const std::vector<World::MapLayer>& layers = m_world.GetScene().GetSettings().layers.GetAll();
	const int32_t count = static_cast<int32_t>(layers.size());
	return index >= 0 && index < count ? layers[count - 1 - index].id : "";
}

// 지구 표현을 켜고 끔. index: kEarthFeatures의 번호, -1이면 모두
void CSHPViewerStudyView::ShowEarth(int32_t index, bool isShown)
{
	if (!m_world.IsReady()) return;
	World::WorldSettings& settings = m_world.GetScene().GetSettings();
	const bool wasRelief = settings.isShowRelief;
	if (index < 0) settings.ShowEarth(isShown);
	else settings.*World::kEarthFeatures[index].isShown = isShown;

	// 땅이 바뀌면 콘텐츠의 물리 계산과 재던 지점이 화면과 어긋남
	if (settings.isShowRelief != wasRelief) {
		if (m_content.IsRunning()) {
			settings.isShowRelief = wasRelief;
			if (index >= 0) AfxMessageBox(_T("땅의 높낮이는 콘텐츠를 끝낸 뒤에 바꿀 수 있습니다."));
		}
		else {
			m_measure.Start(MeasureTool::Kind::None);
			ShowPickedInfo({}); // 바꾸기 전 땅의 건물 정보는 닫음
		}
	}
	m_world.GetScene().ApplySettings();
	UpdateWorldPage();
}

// config.ini에 적은 지도 그림(ImageLayer1 ~ 9)을 꺼 둔 레이어로 더함
void CSHPViewerStudyView::AddConfigLayers()
{
	World::MapLayers& layers = m_world.GetScene().GetSettings().layers;
	for (int32_t i = 1; i <= 9; i++) {
		const std::string  name = "ImageLayer" + std::to_string(i);
		const std::wstring text = AppConfig::Get(name);
		if (text.empty()) continue;
		World::ImageSource source;
		source.id = "config." + std::to_string(i);
		if (!World::ReadImageSource(text, source) || !layers.AddImage(source, false)) World::Log("config.ini: " + name + "을 읽지 못함");
	}
}

// 편집 화면에서 고쳐 저장한 건물을 3D 지도에 반영한다. 변환은 TileConverter가 따로 실행되어 처리하므로 그동안 지도를 계속 쓸 수 있다
void CSHPViewerStudyView::StartRebuild()
{
	if (m_converter) return;

	// 변환 프로그램과 원본 폴더 확인
	wchar_t exePath[MAX_PATH];
	GetModuleFileNameW(nullptr, exePath, MAX_PATH);
	std::filesystem::path converterPath = std::filesystem::path(exePath).replace_filename(L"TileConverter.exe");
	std::error_code error;
	if (!std::filesystem::exists(converterPath, error)) { AfxMessageBox(_T("TileConverter.exe가 없습니다. 솔루션 전체를 빌드하세요.")); return; }
	if (m_world.GetShpFolder().empty()) { AfxMessageBox(_T("원본 SHP 폴더를 찾지 못했습니다. config.ini의 ShpFolder를 확인하세요.")); return; }

	// 화면 가운데에서 경도, 위도로 0.01도씩 넓힌 범위를 갱신
	World::PickResult pick = m_world.GetScene().Pick(0.0, 0.0);
	const World::WorldCamera& camera = m_world.GetScene().GetCamera();
	glm::dvec2 centerLonLat = pick.isHit ? glm::dvec2(pick.lonLat) : glm::dvec2(camera.m_longitude, camera.m_latitude);
	std::wstring tilePath(CA2W(m_world.GetScene().GetTileFile().c_str(), CP_UTF8));
	CString command;
	command.Format(L"\"%s\" \"%s\" \"%s\" --update --threads 6 --box %.6f %.6f %.6f %.6f",
		converterPath.c_str(), m_world.GetShpFolder().c_str(), std::filesystem::absolute(tilePath, error).c_str(),
		centerLonLat.x - 0.01, centerLonLat.y - 0.01, centerLonLat.x + 0.01, centerLonLat.y + 0.01);

	// 실행만 하고 끝나는 것은 CheckRebuild에서 확인
	STARTUPINFOW startupInfo{ sizeof(startupInfo) };
	PROCESS_INFORMATION processInfo{};
	if (!CreateProcessW(nullptr, command.GetBuffer(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startupInfo, &processInfo)) {
		AfxMessageBox(_T("TileConverter.exe를 실행하지 못했습니다."));
		return;
	}
	CloseHandle(processInfo.hThread);
	m_converter = processInfo.hProcess;
	m_panelLeft.m_pageWorld.SetRebuilding(true);
}

// 변환 프로그램이 끝났으면 새 건물 타일을 지도에 반영
void CSHPViewerStudyView::CheckRebuild()
{
	if (!m_converter || WaitForSingleObject(m_converter, 0) != WAIT_OBJECT_0) return;
	DWORD exitCode = 1;
	GetExitCodeProcess(m_converter, &exitCode);
	CloseHandle(m_converter);
	m_converter = nullptr;
	m_panelLeft.m_pageWorld.SetRebuilding(false);
	if (exitCode == 0) {
		m_world.GetScene().ReloadBuildings();
		m_content.GetPhysics().ReloadBuildings();
		if (!m_content.IsRunning() && m_measure.GetCurrent() == MeasureTool::Kind::None) ShowPickedInfo({}); // 고치기 전의 건물 정보는 닫음
		m_measure.OnBuildingsChanged();
	}
	else AfxMessageBox(_T("건물을 갱신하지 못했습니다. 건물을 지우거나 건물 파일을 더하고 뺐으면 전체를 다시 변환해야 합니다. 3D 지도는 바뀌지 않았습니다."));
}

// 고른 콘텐츠를 시작하거나 끝냄. 시작할 때는 재는 도구와 고른 건물을 정리
void CSHPViewerStudyView::StartContent(int32_t index, const std::vector<int32_t>& choices)
{
	if (index < 0) m_content.Stop();
	else if (m_world.IsReady()) {
		m_measure.Start(MeasureTool::Kind::None);
		m_panelRight.Show(false);
		m_world.GetScene().Select({});
		UpdateViewport(m_uiSize.clientWidth, m_uiSize.clientHeight);
		m_content.Run(index, choices);
	}
	if (m_world.IsReady()) UpdateWorldPage(); // 콘텐츠가 바꾼 설정을 표시
	m_panelLeft.m_pageContent.SetRunning(m_content.IsRunning());
}

// 3D 지도 한 프레임 그리기
void CSHPViewerStudyView::RenderWorld()
{
	m_layerManager.RenderWorld([this] { m_world.Render(); }, m_uiSize, m_panelRight.GetWidth());
}

// "3D 지도" 탭의 안내문에 카메라 위치와 자료 출처 표시
void CSHPViewerStudyView::UpdateWorldInfo(float fps)
{
	const World::WorldCamera& camera = m_world.GetScene().GetCamera();
	CString text;
	text.Format(_T("경도 %.5f  위도 %.5f\n카메라 높이 %.0f m, 땅 높이 %.1f m\n왼쪽 끌기 이동, 오른쪽 끌기 회전, 휠 확대\n")
		_T("Ctrl을 누르고 켜면 배경 지도를 겹침\n자료: 국토지리정보원, 국토교통부, NOAA ETOPO 2022"),
		camera.m_longitude, camera.m_latitude, camera.m_height, m_world.GetScene().GetGroundHeight(camera.m_longitude, camera.m_latitude));
	const std::wstring credits = m_world.GetScene().GetCredits();
	if (!credits.empty()) text += CString(_T(", ")) + credits.c_str();
	const std::wstring imageError = m_world.GetScene().GetImageError();
	if (!imageError.empty()) text = _T("지도 그림을 받지 못함: ") + CString(imageError.c_str()) + _T("\n") + text;
	m_panelLeft.m_pageWorld.SetInfo(text);
}

// 클릭한 곳의 위치와 건물 속성을 오른쪽 패널에 표시
void CSHPViewerStudyView::ShowPickedInfo(const World::PickResult& pick)
{
	m_world.GetScene().Select(pick);
	ShowResult(pick.isBuilding ? m_world.DescribePick(pick) : CString());
}

// 오른쪽 패널에 글 표시, 빈 글이면 패널을 닫음
void CSHPViewerStudyView::ShowResult(const CString& text)
{
	if (!text.IsEmpty()) m_panelRight.SetPickingInfo(text);
	else m_panelRight.Show(false);
	if (m_inspect.IsActive()) World::Log(std::string(CW2A(text, CP_UTF8)));
	UpdateViewport(m_uiSize.clientWidth, m_uiSize.clientHeight); // 오른쪽 패널만큼 지도 영역을 다시 계산
}

// 검사 모드: 왼쪽·오른쪽 패널을 확인할 수 있게 창 전체를 그림으로 저장
void CSHPViewerStudyView::SaveWindow(const std::string& name)
{
	CWnd* frame = GetParentFrame();
	CRect rect;
	frame->GetWindowRect(rect);
	CImage image;
	image.Create(rect.Width(), rect.Height(), 24);
	::PrintWindow(frame->GetSafeHwnd(), image.GetDC(), 2); // 2: 화면 카드가 그린 부분까지
	image.ReleaseDC();
	if (image.GetPixel(rect.Width() / 2, 10) == 0) { // 화면이 잠겨 있으면 패널만
		::PrintWindow(frame->GetSafeHwnd(), image.GetDC(), 0);
		image.ReleaseDC();
	}
	image.Save((m_inspect.GetOutFolder() / (name + ".png")).c_str(), Gdiplus::ImageFormatPNG);
}

// 검사 모드: 카메라 위치별 화면과 측정값 저장
void CSHPViewerStudyView::StartInspect()
{
	InspectRunner::Hooks hooks;
	hooks.setCamera = [this](const InspectRunner::Pose& pose) {
		if (m_isWorldMode) {
			World::WorldCamera& camera = m_world.GetScene().GetCamera();
			camera.m_longitude = pose.longitude;
			camera.m_latitude  = pose.latitude;
			camera.m_height    = pose.height;
			camera.m_heading   = pose.heading;
			camera.m_tilt      = pose.tilt;
			camera.Update(m_world.GetScene().GetFrame());
			m_world.GetScene().ReDraw();
			return;
		}
		m_camera.SetPose(glm::dvec3(Geo::GetTm5186().Forward({ pose.longitude, pose.latitude }), pose.height), pose.heading, pose.tilt);
		m_layerManager.ReDraw();
	};
	hooks.isIdle = [this] { return m_isWorldMode ? m_world.GetScene().IsIdle() : m_layerManager.IsMapIdle(); };
	hooks.render = [this] {
		if (m_isWorldMode) { RenderWorld(); return; }
		m_layerManager.ReDraw();
		m_layerManager.Render(m_camera, m_uiSize, m_hitPoint);
	};
	hooks.command = [this](const std::string& name, const std::vector<std::string>& values) {
		if (name != "set" || values.size() < 2) return;
		bool isOn = values[1] == "1";

		// 3D 지도
		if (m_isWorldMode) {
			World::WorldSettings& settings = m_world.GetScene().GetSettings();
			World::MapLayers& layers = settings.layers;
			if (values[0] == "map" && !isOn) layers.ShowKind(World::LayerKind::Image, false);
			if (values[0] == "map" && isOn)  { layers.Show("world.photo", true); layers.Choose("vworld.base"); }
			if (values[0] == "building")  layers.ShowKind(World::LayerKind::Building, isOn);
			if (values[0] == "satellite") layers.Choose(isOn ? "vworld.satellite" : "vworld.base");
			if (values.size() >= 3) { // 레이어 이름과 값
				if (values[0] == "layer")   layers.Show(values[1], values[2] == "1");
				if (values[0] == "add") {                                                       // config.ini의 ImageLayer와 같은 글 (빈칸 없이)
					World::ImageSource source;
					source.id = values[1];
					const bool isAdded = World::ReadImageSource(std::wstring(CA2W(values[2].c_str(), CP_UTF8)), source) && layers.AddImage(source);
					World::Log("layer: " + values[1] + (isAdded ? " 더함" : " 더하지 못함"));
				}
				if (values[0] == "opacity") layers.SetOpacity(values[1], std::stof(values[2])); // 0~1
				if (values[0] == "move")    layers.Move(values[1], std::stoi(values[2]));       // 양수면 위로
			}
			for (int32_t i = 0; i < static_cast<int32_t>(std::size(World::kEarthFeatures)); i++) // relief, wave, sky, daynight, shadow, ambient, fog
				if (values[0] == World::kEarthFeatures[i].id) ShowEarth(i, isOn);
			if (values[0] == "earth")     ShowEarth(-1, isOn); // 지구 표현 모두
			if (values[0] == "section")   m_panelLeft.m_pageWorld.SelectSection(static_cast<CWorldPage::Control>(CWorldPage::LayerSection + std::stoi(values[1]))); // 0 레이어, 1 지구 표현, 2 건물 색
			if (values[0] == "globe")     settings.isGlobe        = isOn;
			if (values[0] == "hour")      settings.hour           = std::stod(values[1]);
			if (values[0] == "samples")   settings.samples        = std::stoi(values[1]);
			if (values[0] == "content") { // 콘텐츠 번호나 이름, 이어서 설정마다 고른 번호. -1이면 끝내기
				const bool isNumber = std::isdigit(static_cast<unsigned char>(values[1][0])) || values[1][0] == '-';
				std::vector<int32_t> choices;
				for (size_t i = 2; i < values.size(); i++) choices.push_back(std::stoi(values[i]));
				const int32_t index = isNumber ? std::stoi(values[1]) : FindContent(values[1]);
				if (!isNumber && index < 0) World::Log("content: " + values[1] + "이라는 콘텐츠가 없음");
				StartContent(index, choices);
			}
			if (values[0] == "rebuild") {
				StartRebuild();
				if (m_converter) { WaitForSingleObject(m_converter, INFINITE); CheckRebuild(); }
			}
			if (values[0] == "button")    m_content.OnButton(std::stoi(values[1]));
			if (values[0] == "key" && values.size() >= 3) // 키 하나(글자 또는 가상 키 번호)를 누르거나 뗌
				m_content.OnKey(values[1].size() > 1 ? std::stoi(values[1]) : values[1][0], values[2] == "1");
			if (values[0] == "walk" && values.size() >= 3)
				World::Log(m_content.TestWalk(std::stod(values[1]), std::stod(values[2]), values.size() > 3 ? std::stod(values[3]) : 60.0));
			if (values[0] == "click" && values.size() >= 3) // 화면 위치 -1~1
				m_content.OnClick(m_world.GetScene().Pick(std::stod(values[1]), std::stod(values[2])));
			if (values[0] == "run") { // 콘텐츠 시간을 몇 초 진행
				for (int32_t i = 0; i < std::stod(values[1]) * 60.0; i++) m_content.Update(1.0 / 60.0);
			}
			if (values[0] == "mouse" && values.size() >= 4) // down, up, rdown, rup, move, wheel, cancel과 화면 위치 -1~1, 휠 칸 수
				m_world.TestMouse(values[1], std::stod(values[2]), std::stod(values[3]), values.size() > 4 ? std::stod(values[4]) : 0.0);
			if (values[0] == "pointat" && values.size() >= 4) { // 화면 위치 -1~1이 가리키는, 해발이 그 값인 곳
				glm::dvec3 lonLat;
				const bool isHit = m_content.GetPointAt({ std::stof(values[1]), std::stof(values[2]) }, std::stod(values[3]), lonLat);
				char text[128];
				sprintf_s(text, "pointat: %s %.6f %.6f %.1f", isHit ? "hit" : "none", isHit ? lonLat.x : 0.0, isHit ? lonLat.y : 0.0, isHit ? lonLat.z : 0.0);
				World::Log(text);
			}
			if (values[0] == "pick" && values.size() >= 3) { // 화면 위치 -1~1
				World::PickResult pick = m_world.GetScene().Pick(std::stod(values[1]), std::stod(values[2]));
				ShowPickedInfo(pick);
			}

			// 건물 색칠과 재는 도구
			World::BuildingStyles& styles = m_world.GetScene().GetStyles();
			if (values[0] == "field")     OnWorldControl(CWorldPage::Field, std::stoi(values[1]));  // 색칠 기준 번호, 0이면 끄기
			if (values[0] == "date")      OnWorldControl(CWorldPage::Date, std::stoi(values[1]));   // 1월 1일부터 센 날
			if (values[0] == "measure")   OnWorldControl(isOn ? CWorldPage::Measure : CWorldPage::Sunlight, values[1] != "0"); // 1 거리, 2 일조, 0 끝내기
			if (values[0] == "point" && values.size() >= 3) // 화면 위치 -1~1
				m_measure.OnClick(m_world.GetScene().Pick(std::stod(values[1]), std::stod(values[2])));
			if (values[0] == "window")    { UpdateWorldPage(); SaveWindow(values[1]); } // 패널까지 들어간 창 전체를 저장
			if (values[0] == "class" && values.size() >= 3) // 범례의 등급 보이기·숨기기
				OnWorldControl(CWorldPage::Legend, std::stoi(values[1]) * 2 + (values[2] == "1" ? 1 : 0));
			if ((values[0] == "hide" || values[0] == "paint") && values.size() >= 3) { // 화면 위치의 건물을 숨기거나 빨갛게 칠함
				World::PickResult pick = m_world.GetScene().Pick(std::stod(values[1]), std::stod(values[2]));
				if (pick.isBuilding && values[0] == "hide")  styles.Hide(World::BuildingStyles::GetBuildingId(pick.building));
				if (pick.isBuilding && values[0] == "paint") styles.SetColor(World::BuildingStyles::GetBuildingId(pick.building), { 230, 40, 40 });
			}
			if ((values[0] == "drag" || values[0] == "orbit" || values[0] == "wheel") && values.size() >= 5)
				World::Log(m_world.TestControl(values[0], std::stod(values[1]), std::stod(values[2]), std::stod(values[3]), std::stod(values[4])));
			m_world.GetScene().ApplySettings();
			return;
		}

		// SHP 편집 화면
		if (values[0] == "map")      m_uiState.isShowMap      = isOn;
		if (values[0] == "building") m_uiState.isShowBuilding = isOn;
		m_layerManager.ReDraw();
	};
	hooks.finish = [] { AfxGetMainWnd()->PostMessage(WM_CLOSE); };
	if (!m_inspect.Start(GetCommandLineW(), hooks)) return;
	m_layerManager.m_beforeSwap = [this] { m_inspect.CaptureIfNeeded(); };
	eglSwapInterval(m_layerManager.m_display, 0); // 모니터 주기를 기다리지 않아야 실제 그리는 시간이 나옴
}

// 측정용
void CSHPViewerStudyView::TestTimeAboutAltitude(double altitude)
{
	glm::dvec3 pos = m_camera.transform.position;
	pos.z = altitude; // 측정용 고정 줌 높이 (렌더객체 1만~3만 나오던 값으로)

	TCHAR buf[256];
	_stprintf_s(buf, _T("[click P] 높이= %f\n"), pos.z);
	OutputDebugString(buf);

	m_camera.transform.position = pos;

	m_panTime = 0.0;
	m_panCenter = m_camera.transform.position; // 현재 위치를 기준점으로
	m_panRangeX = 100000; // 이동 폭
	m_autoPanning = true;
}

#pragma endregion

#pragma region 파일 열기

// 파일 끌어다 놓기
void CSHPViewerStudyView::OnDropFiles(HDROP hDropInfo)
{
	auto totalStart = std::chrono::steady_clock::now();

	std::vector<std::filesystem::path> paths;
	UINT fileCount = DragQueryFile(hDropInfo, 0xFFFFFFFF, nullptr, 0);
	for (UINT i = 0; i < fileCount; i++) {
		CString filePath;
		UINT    length = DragQueryFile(hDropInfo, i, nullptr, 0);
		DragQueryFile(hDropInfo, i, filePath.GetBuffer(length + 1), length + 1);
		filePath.ReleaseBuffer();

		// .shp, .shx, .dbf를 함께 끌어 놓아도 한 번만 읽음
		std::filesystem::path path = filePath.GetString();
		CString extension = path.extension().c_str();
		if (extension.CompareNoCase(_T(".shx")) == 0 || extension.CompareNoCase(_T(".dbf")) == 0) path.replace_extension(".shp");
		if (std::find(paths.begin(), paths.end(), path) == paths.end()) paths.push_back(path);
	}
	DragFinish(hDropInfo);
	OpenShpFiles(paths);

	PrintElapsedTime(L"OnDropFiles 전체", totalStart);
}

// SHP 파일 직접 선택
void CSHPViewerStudyView::OnFileOpenShp()
{
	CFileDialog dlg(TRUE, _T("shp"), nullptr, OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR, _T("Shapefile (*.shp)|*.shp||"));
	if (dlg.DoModal() != IDOK) return;

	OpenShpFiles({ dlg.GetPathName().GetString() });
}

// 변경된 레이어 저장 (Ctrl+S, 레이어 저장 버튼)
void CSHPViewerStudyView::OnFileSaveLayer()
{
	if (m_layerManager.m_editObject.HasUnsavedEdit() && !FinishEdit(true)) return; // 편집 중인 객체도 함께 저장

	std::vector<int32_t> targets = m_layerManager.GetDirtyLayerIds(true); // 선택된 레이어 또는 보이는 레이어들
	if (targets.empty()) { AfxMessageBox(_T("저장할 변경사항이 없습니다.")); return; }

	CString msg;
	msg.Format(_T("%d개 레이어에 저장되지 않은 변경사항이 있습니다.\n저장하시겠습니까?"), (int)targets.size());
	if (AfxMessageBox(msg, MB_YESNO | MB_ICONQUESTION) != IDYES) return;

	if (SaveLayers(targets) == 0) AfxMessageBox(_T("저장이 완료되었습니다."));
}

// 레이어 저장, 저장하지 못한 이유를 알리고 그 수를 반환
int32_t CSHPViewerStudyView::SaveLayers(const std::vector<int32_t>& layerIds)
{
	int32_t failCount = 0;
	CString reasons;
	for (int32_t id : layerIds) {
		if (m_layerManager.SaveLayer(id)) continue;
		failCount++;
		Layer* layer = m_layerManager.GetLayerById(id);
		if (layer) reasons += CString(layer->m_name.c_str()) + _T(": ") + m_layerManager.GetSaveError() + _T("\n");
	}
	if (failCount == 0) return 0;

	CString msg;
	msg.Format(_T("%d개 레이어를 저장하지 못했습니다.\n"), (int)failCount);
	AfxMessageBox(msg + reasons, MB_ICONERROR);
	return failCount;
}

// 폴더 선택 -> 안에 있는 shp 전부 읽기
void CSHPViewerStudyView::OnFileOpenFolder()
{
	// Vista 이상 폴더 선택 다이얼로그
	IFileOpenDialog* pDialog = nullptr;
	CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pDialog));

	DWORD options;
	pDialog->GetOptions(&options);
	pDialog->SetOptions(options | FOS_PICKFOLDERS);

	if (FAILED(pDialog->Show(m_hWnd))) { pDialog->Release(); return; }

	IShellItem* pItem = nullptr;
	pDialog->GetResult(&pItem);

	PWSTR folderPath = nullptr;
	pItem->GetDisplayName(SIGDN_FILESYSPATH, &folderPath);

	std::filesystem::path folder = folderPath;
	CoTaskMemFree(folderPath);
	pItem->Release();
	pDialog->Release();

	// 폴더 안 .shp 파일 전부 수집
	std::vector<std::filesystem::path> paths;
	for (const auto& entry : std::filesystem::directory_iterator(folder))
		if (CString(entry.path().extension().c_str()).CompareNoCase(_T(".shp")) == 0) paths.push_back(entry.path());
	OpenShpFiles(paths);
}

// SHP 여러 개 읽기, 읽지 못한 파일은 알림
void CSHPViewerStudyView::OpenShpFiles(const std::vector<std::filesystem::path>& paths)
{
	CString failedNames;
	bool    isOpened = false;

	for (const std::filesystem::path& path : paths) {
		size_t layerCount = m_layerManager.m_layers.size();
		bool   isParsed   = false;

		try { isParsed = m_shpLoader.Parse(path, m_layerManager); }
		catch (const std::exception&) { // 메모리 부족이나 손상된 파일. 읽다 만 레이어는 지움
			if (m_layerManager.m_layers.size() > layerCount) m_layerManager.DeleteLayer(m_layerManager.m_layers.back()->m_id);
		}

		if (isParsed) isOpened = true;
		else          failedNames += CString(path.filename().c_str()) + _T("\n");
	}

	if (isOpened) OpenFileCommon();
	if (!failedNames.IsEmpty()) AfxMessageBox(_T("읽을 수 없는 파일입니다.\n") + failedNames, MB_ICONERROR);
}

// 파일 열기 공통 (파일 연 이후 공통동작)
void CSHPViewerStudyView::OpenFileCommon()
{
	if (m_layerManager.m_layers.empty()) return;
	if (m_isWorldMode) { m_panelLeft.SelectTab(0); SetWorldMode(false); } // 연 파일이 보이는 편집 화면으로

	// 렌더러가 없는 레이어(폴더로 여러 개 열었을 때 back() 외의 레이어들 포함)를 전부 초기화
	for (auto& layer : m_layerManager.m_layers) {
		if (layer && !layer->m_renderer)
			layer->m_renderer = std::make_unique<Renderer>(m_hWnd, *layer, *layer->m_quadTree);
	}

	m_camera.Init(m_layerManager.m_layers.back()->m_boundingBox, m_uiSize.clientWidth - m_uiSize.panelWidth, m_uiSize.clientHeight);
	m_hitPoint = glm::dvec3(m_layerManager.m_layers.back()->m_boundingBox.GetCenter(), 0.0);
	m_panelLeft.m_pageControl.RefreshLayerList(m_layerManager);
	//m_layerManager.m_layers.back()->m_renderer = std::make_unique<Renderer>(m_hWnd, *m_layerManager.m_layers.back(), *m_layerManager.m_layers.back()->m_quadTree);
	m_layerManager.ReDraw();
}

bool CSHPViewerStudyView::ConfirmSaveBeforeClose()
{
	if (m_layerManager.m_editObject.HasUnsavedEdit() && !FinishEdit(true)) return false;

	std::vector<int32_t> dirtyIds = m_layerManager.GetDirtyLayerIds(false); // 전체 레이어 대상
	if (dirtyIds.empty()) return true;

	CString msg;
	msg.Format(_T("%d개 레이어에 저장되지 않은 변경사항이 있습니다.\n저장하고 종료하시겠습니까?"), (int)dirtyIds.size());
	int result = AfxMessageBox(msg, MB_YESNOCANCEL | MB_ICONWARNING);
	if (result == IDCANCEL) return false;
	return result == IDNO || SaveLayers(dirtyIds) == 0; // 저장하지 못했으면 종료하지 않음
}

#pragma endregion