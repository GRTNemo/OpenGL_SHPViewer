#pragma once
#include "framework.h"
#include "UIState.h"
#include <functional>
#include <memory>
#include <vector>

struct WorldPageCallbacks
{
    std::function<void(int32_t id, int32_t value)> onChange; // id: CWorldPage::Control, value: 체크 여부나 슬라이더 값
};

// 3D 지도 탭: 지도 종류, 보이는 것, 시각을 바꾼다
class CWorldPage : public CWnd
{
public:
    enum Control { Satellite = 5000, ShowMap, ShowBuilding, ShowShadow, Globe, Hour, Info, HourText, Rebuild };

    bool Create(CWnd* parent, UINT id);
    void CreateTabControls();
    void Resize(UISize& uiSize);
    void SetCallbacks(const WorldPageCallbacks& callback) { m_callback = callback; }
    void SetValue(Control id, int32_t value); // 화면 상태를 버튼에 반영
    void SetInfo(const CString& text);        // 아래쪽 안내문
    void SetRebuilding(bool isRunning);       // 건물을 다시 만드는 동안 단추를 막음

private:
    WorldPageCallbacks m_callback;
    CButton m_buttons[5], m_buttonRebuild;
    CStatic m_staticHour, m_staticInfo;
    CSliderCtrl m_sliderHour;
    CFont   m_fontSmall;
    CString m_infoText;

    void UpdateHourText();
    afx_msg void OnButton(UINT id);
    afx_msg void OnRebuild();
    afx_msg void OnHScroll(UINT nSBCode, UINT nPos, CScrollBar* pScrollBar);
    DECLARE_MESSAGE_MAP()
};
