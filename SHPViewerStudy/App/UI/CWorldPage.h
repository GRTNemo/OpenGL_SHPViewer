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

// 3D 지도 탭: 지도 종류, 보이는 것, 날짜와 시각, 건물 색칠, 재는 도구
class CWorldPage : public CWnd
{
public:
    enum Control {
        Satellite = 5000, ShowMap, ShowBuilding, ShowShadow, Globe, Rebuild, Measure, Sunlight, HideBuilding, ShowHidden, // 단추
        Hour, Date, HourText, DateText, Field, Legend, Info
    };

    bool Create(CWnd* parent, UINT id);
    void CreateTabControls();
    void Resize(UISize& uiSize);
    void SetCallbacks(const WorldPageCallbacks& callback) { m_callback = callback; }
    void SetValue(Control id, int32_t value); // 화면 상태를 버튼에 반영
    void SetLegend(std::vector<CLegend::Row> rows) { m_legend.SetRows(std::move(rows)); }
    void SetInfo(const CString& text);        // 아래쪽 안내문
    void SetRebuilding(bool isRunning);       // 건물을 다시 만드는 동안 단추를 막음

private:
    static constexpr int32_t kButtonCount = 10; // Satellite ~ ShowHidden
    static bool IsToggle(int32_t id) { return id <= Globe || id == Measure || id == Sunlight; } // 눌린 채로 있는 단추인지

    WorldPageCallbacks m_callback;
    CButton     m_buttons[kButtonCount]; // Control 순서
    CStatic     m_staticHour;            // 시각 글
    CStatic     m_staticDate;            // 날짜 글
    CStatic     m_staticInfo;            // 아래쪽 안내문
    CSliderCtrl m_sliderHour;            // 시각 (10분 단위)
    CSliderCtrl m_sliderDate;            // 1월 1일부터 센 날 (1~365)
    CComboBox   m_comboField;            // 건물 색을 정하는 속성
    CLegend     m_legend;                // 건물 색 범례
    CFont       m_fontButton;            // 단추 글꼴
    CFont       m_fontSmall;             // 글, 목록, 범례 글꼴
    CString     m_infoText;              // 지금 보이는 안내문

    void UpdateTimeText();               // 슬라이더 위치를 시각과 날짜 글로
    afx_msg void OnButton(UINT id);
    afx_msg void OnField();
    afx_msg void OnHScroll(UINT nSBCode, UINT nPos, CScrollBar* pScrollBar);
    DECLARE_MESSAGE_MAP()
};
