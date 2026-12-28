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
    struct Row { std::wstring name; COLORREF color; bool isShown; bool isHatched; };
    std::function<void(int32_t index, bool isShown)> m_onToggle;

    bool Create(CWnd* parent, UINT id);
    void SetRows(std::vector<Row> rows) { m_rows = std::move(rows); Invalidate(); }
    void SetLayout(CFont* font, int32_t rowHeight) { m_font = font; m_rowHeight = rowHeight; Invalidate(); }

private:
    std::vector<Row> m_rows;
    CFont*  m_font = nullptr;
    int32_t m_rowHeight = 20;

    afx_msg void OnPaint();
    afx_msg BOOL OnEraseBkgnd(CDC*) { return TRUE; }
    afx_msg void OnLButtonDown(UINT flags, CPoint point);
    DECLARE_MESSAGE_MAP()
};

// 3D 지도 탭: 지도 종류, 보이는 것, 날짜와 시각, 건물 색칠, 재는 도구
class CWorldPage : public CWnd
{
public:
    enum Control { Satellite = 5000, ShowMap, ShowBuilding, ShowShadow, Globe, Rebuild, Measure, Sunlight, HideBuilding, ShowHidden, Hour, Date, HourText, DateText, Field, Legend, Info };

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
    static bool IsToggle(int32_t id) { return id <= Globe || id == Measure || id == Sunlight; }

    WorldPageCallbacks m_callback;
    CButton m_buttons[kButtonCount];
    CStatic m_staticHour, m_staticDate, m_staticInfo;
    CSliderCtrl m_sliderHour, m_sliderDate;
    CComboBox m_comboField;
    CLegend m_legend;
    CFont   m_fontButton, m_fontSmall;
    CString m_infoText;

    void UpdateTimeText();
    afx_msg void OnButton(UINT id);
    afx_msg void OnField();
    afx_msg void OnHScroll(UINT nSBCode, UINT nPos, CScrollBar* pScrollBar);
    DECLARE_MESSAGE_MAP()
};
