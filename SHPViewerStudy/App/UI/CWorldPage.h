#pragma once
#include "framework.h"
#include "UIState.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct WorldPageCallbacks
{
    std::function<void(int32_t id, int32_t value)> onChange; // id: CWorldPage::Control, value: 체크 여부나 슬라이더 값
    std::function<void(int32_t index, bool isShown, bool isTogether)> onLayerShow; // index: 위에서부터 센 레이어, isTogether: 다른 배경 지도를 끄지 않음
    std::function<void(int32_t index, int32_t steps)>   onLayerMove;    // steps: 양수면 위로
    std::function<void(int32_t index, int32_t percent)> onLayerOpacity; // percent: 0 안 보임 ~ 100 불투명
    std::function<void(int32_t index, bool isShown)>    onEarthShow;    // index: 지구 표현의 번호, -1이면 모두
};

// 건물 색의 뜻을 보여 주는 범례. 줄을 누르면 그 등급의 건물을 숨기거나 다시 보임
class CLegend : public CWnd
{
public:
    struct Row
    {
        std::wstring name;      // 등급 이름
        COLORREF     color;     // 건물에 칠한 색
        bool         isShown;   // 그 등급의 건물이 보이는지
        bool         isHatched; // 빗금으로 칠할지
    };
    std::function<void(int32_t index, bool isShown)> m_onToggle; // 줄을 눌렀을 때. isShown: 새로 바뀔 상태

    bool Create(CWnd* parent, UINT id);
    void SetRows(std::vector<Row> rows) { m_rows = std::move(rows); Invalidate(); }
    void SetLayout(CFont* font, int32_t rowHeight)
    {
        m_font      = font;
        m_rowHeight = rowHeight;
        Invalidate();
    }

private:
    std::vector<Row> m_rows;           // 위에서부터 그릴 등급
    CFont*  m_font      = nullptr;     // 페이지가 가진 글꼴을 빌려 씀
    int32_t m_rowHeight = 20;          // 한 줄 높이 (픽셀)

    afx_msg void OnPaint();
    afx_msg BOOL OnEraseBkgnd(CDC*) { return TRUE; } // OnPaint가 바탕까지 그리므로 지우지 않아 깜빡임을 막음
    afx_msg void OnLButtonDown(UINT flags, CPoint point);
    DECLARE_MESSAGE_MAP()
};

// 3D 지도 탭: 날짜와 시각, 재는 도구, 그 아래에 레이어·지구 표현·건물 색 가운데 하나
class CWorldPage : public CWnd
{
public:
    enum Control {
        Globe = 5000, Rebuild, Measure, Sunlight, HideBuilding, ShowHidden, // 단추
        LayerSection, EarthSection, StyleSection,                           // 아래쪽에 보일 묶음을 고르는 단추
        FirstAction, SecondAction,                                          // 목록 아래 단추: 레이어면 위로·아래로, 지구 표현이면 모두 켜기·끄기
        Hour, Date, HourText, DateText, Field, Legend, Info, List, Opacity, OpacityText
    };
    struct ListRow // 켜고 끄는 목록의 한 줄
    {
        std::wstring name;
        bool         isShown;
        int32_t      opacity; // 불투명한 정도 (0~100). 바꿀 수 없으면 -1
        bool operator==(const ListRow&) const = default;
    };

    bool Create(CWnd* parent, UINT id);
    void CreateTabControls();
    void Resize(UISize& uiSize);
    void SetCallbacks(const WorldPageCallbacks& callback) { m_callback = callback; }
    void SetValue(Control id, int32_t value); // 화면 상태를 버튼에 반영
    void SetLayers(std::vector<ListRow> rows);        // 위에 놓인 레이어부터
    void SetEarth(std::vector<ListRow> rows);         // 지구 표현
    void SelectSection(Control section);              // 아래쪽에 보일 묶음 (LayerSection ~ StyleSection)
    void SetLegend(std::vector<CLegend::Row> rows) { m_legend.SetRows(std::move(rows)); }
    void SetInfo(const CString& text);        // 아래쪽 안내문
    void SetRebuilding(bool isRunning);       // 건물을 다시 만드는 동안 단추를 막음

private:
    static constexpr int32_t kButtonCount = 11; // Globe ~ SecondAction
    static bool IsToggle(int32_t id) { return id == Globe || id == Measure || id == Sunlight || (id >= LayerSection && id <= StyleSection); } // 눌린 채로 있는 단추인지

    WorldPageCallbacks m_callback;
    CButton     m_buttons[kButtonCount]; // Control 순서
    CStatic     m_staticHour;            // 시각 글
    CStatic     m_staticDate;            // 날짜 글
    CStatic     m_staticInfo;            // 아래쪽 안내문
    CSliderCtrl m_sliderHour;            // 시각 (10분 단위)
    CSliderCtrl m_sliderDate;            // 1월 1일부터 센 날 (1~365)
    CComboBox   m_comboField;            // 건물 색을 정하는 속성
    CLegend     m_legend;                // 건물 색 범례
    CCheckListBox m_list;                // 레이어나 지구 표현을 켜고 끄는 목록
    CSliderCtrl m_sliderOpacity;         // 고른 레이어의 불투명한 정도 (0~100)
    CStatic     m_staticOpacity;         // 그 값을 적은 글
    std::vector<ListRow> m_layers;       // 위에 놓인 것부터
    std::vector<ListRow> m_earth;        // 지구 표현
    Control     m_section  = LayerSection; // 지금 보이는 묶음
    int32_t     m_selected = 0;          // 고른 레이어. 위에서부터 셈
    CFont       m_fontButton;            // 단추 글꼴
    CFont       m_fontSmall;             // 글, 목록, 범례 글꼴
    CString     m_infoText;              // 지금 보이는 안내문

    void UpdateTimeText();               // 슬라이더 위치를 시각과 날짜 글로
    void UpdateList();                   // 지금 묶음의 내용을 목록에 채움
    void UpdateOpacity();                // 고른 레이어의 불투명한 정도를 슬라이더에 표시
    afx_msg void OnListCheck();
    afx_msg void OnListSelect();
    afx_msg void OnButton(UINT id);
    afx_msg void OnField();
    afx_msg void OnHScroll(UINT nSBCode, UINT nPos, CScrollBar* pScrollBar);
    DECLARE_MESSAGE_MAP()
};
