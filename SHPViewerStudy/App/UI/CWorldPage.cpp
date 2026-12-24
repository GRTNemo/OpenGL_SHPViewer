#include <pch.h>
#include "CWorldPage.h"

BEGIN_MESSAGE_MAP(CWorldPage, CWnd)
    ON_WM_HSCROLL()
    ON_BN_CLICKED(CWorldPage::Rebuild, &CWorldPage::OnRebuild)
    ON_CONTROL_RANGE(BN_CLICKED, CWorldPage::Satellite, CWorldPage::Globe, &CWorldPage::OnButton)
END_MESSAGE_MAP()

bool CWorldPage::Create(CWnd* parent, UINT id)
{
    return CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1)), _T(""), WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, CRect(0, 0, 10, 10), parent, id) == TRUE;
}

void CWorldPage::CreateTabControls()
{
    const LPCTSTR names[] = { _T("위성 사진"), _T("지도"), _T("건물"), _T("그림자"), _T("지구로 보기") };
    for (int32_t i = 0; i < 5; i++) m_buttons[i].Create(names[i], WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE, CRect(0, 0, 10, 10), this, Satellite + i);
    m_staticHour.Create(_T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), this, HourText);
    m_sliderHour.Create(WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS, CRect(0, 0, 10, 10), this, Hour);
    m_sliderHour.SetRange(0, 24 * 6); // 10분 간격
    m_sliderHour.SetTicFreq(18);
    m_sliderHour.SetPos(14 * 6);
    m_staticInfo.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_LEFT, CRect(0, 0, 10, 10), this, Info);
    m_buttonRebuild.Create(_T("이 부근 건물 갱신"), WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, CRect(0, 0, 10, 10), this, Rebuild);
    UpdateHourText();
}

void CWorldPage::SetRebuilding(bool isRunning)
{
    m_buttonRebuild.EnableWindow(!isRunning);
    m_buttonRebuild.SetWindowText(isRunning ? _T("건물 갱신 중...") : _T("이 부근 건물 갱신"));
}

void CWorldPage::OnRebuild() { if (m_callback.onChange) m_callback.onChange(Rebuild, 1); }

void CWorldPage::Resize(UISize& uiSize)
{
    int32_t y = 0, gap = uiSize.buttonHeight + uiSize.marginY, textHeight = static_cast<int32_t>(uiSize.fontSize * 1.5);
    for (CButton& button : m_buttons) { button.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight); y += gap; }
    m_staticHour.MoveWindow(0, y, uiSize.buttonWidth, textHeight); y += textHeight;
    m_sliderHour.MoveWindow(0, y, uiSize.buttonWidth, textHeight); y += textHeight + uiSize.marginY * 2;
    m_buttonRebuild.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight); y += gap + uiSize.marginY;
    m_staticInfo.MoveWindow(0, y, uiSize.buttonWidth, (std::max)(10, uiSize.clientHeight - y - uiSize.buttonHeight * 2));
    if (!uiSize.isFontChanged) return;
    for (CButton& button : m_buttons) button.SetFont(&uiSize.font);
    m_staticHour.SetFont(&uiSize.font); m_buttonRebuild.SetFont(&uiSize.font);
    m_fontSmall.DeleteObject();
    m_fontSmall.CreateFont(-(std::max)(11, uiSize.fontSize * 2 / 3), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, _T("Segoe UI"));
    m_staticInfo.SetFont(&m_fontSmall);
}

void CWorldPage::SetValue(Control id, int32_t value)
{
    if (id >= Satellite && id <= Globe) m_buttons[id - Satellite].SetCheck(value ? BST_CHECKED : BST_UNCHECKED);
    if (id == Hour) { m_sliderHour.SetPos(value); UpdateHourText(); }
}

void CWorldPage::SetInfo(const CString& text)
{
    if (text == m_infoText) return; // 같은 글이면 다시 그리지 않아 깜빡임을 막음
    m_infoText = text;
    m_staticInfo.SetWindowText(text);
}

void CWorldPage::UpdateHourText()
{
    CString text;
    text.Format(_T("시각: %02d:%02d"), m_sliderHour.GetPos() / 6, m_sliderHour.GetPos() % 6 * 10);
    m_staticHour.SetWindowText(text);
}

void CWorldPage::OnButton(UINT id)
{
    if (m_callback.onChange) m_callback.onChange(id, m_buttons[id - Satellite].GetCheck() == BST_CHECKED);
}

void CWorldPage::OnHScroll(UINT code, UINT position, CScrollBar* scrollBar)
{
    if (scrollBar && scrollBar->GetSafeHwnd() == m_sliderHour.GetSafeHwnd()) {
        UpdateHourText();
        if (m_callback.onChange) m_callback.onChange(Hour, m_sliderHour.GetPos());
    }
    CWnd::OnHScroll(code, position, scrollBar);
}
