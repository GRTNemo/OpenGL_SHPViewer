#include <pch.h>
#include "CContentPage.h"

BEGIN_MESSAGE_MAP(CContentPage, CWnd)
    ON_BN_CLICKED(CContentPage::Start, &CContentPage::OnStart)
    ON_LBN_DBLCLK(CContentPage::List, &CContentPage::OnStart)
    ON_CONTROL_RANGE(BN_CLICKED, CContentPage::FirstButton, CContentPage::FirstButton + CContentPage::kButtonCount - 1, &CContentPage::OnButton)
END_MESSAGE_MAP()

bool CContentPage::Create(CWnd* parent, UINT id)
{
    return CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1)), _T(""), WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, CRect(0, 0, 10, 10), parent, id) == TRUE;
}

void CContentPage::CreateTabControls()
{
    m_list.Create(WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, CRect(0, 0, 10, 10), this, List);
    m_buttonStart.Create(_T("시작"), WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, CRect(0, 0, 10, 10), this, Start);
    m_staticText.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_LEFT, CRect(0, 0, 10, 10), this, Text);
    for (int32_t i = 0; i < kButtonCount; i++) m_buttons[i].Create(_T(""), WS_CHILD | BS_PUSHBUTTON | BS_MULTILINE, CRect(0, 0, 10, 10), this, FirstButton + i);
}

void CContentPage::Resize(UISize& uiSize)
{
    int32_t gap = uiSize.buttonHeight + uiSize.marginY, y = 0;
    m_list.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight * 3); y += uiSize.buttonHeight * 3 + uiSize.marginY;
    m_buttonStart.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight); y += gap + uiSize.marginY;
    for (CButton& button : m_buttons) { button.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight); y += gap; }
    m_staticText.MoveWindow(0, y, uiSize.buttonWidth, (std::max)(10, uiSize.clientHeight - y - uiSize.buttonHeight * 2));
    if (!uiSize.isFontChanged) return;
    m_fontSmall.DeleteObject();
    m_fontSmall.CreateFont(-(std::max)(12, uiSize.fontSize * 3 / 4), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, _T("Segoe UI"));
    m_list.SetFont(&m_fontSmall); m_staticText.SetFont(&m_fontSmall);
    m_buttonStart.SetFont(&uiSize.font);
    for (CButton& button : m_buttons) button.SetFont(&m_fontSmall);
}

void CContentPage::SetList(const std::vector<std::wstring>& names)
{
    m_list.ResetContent();
    for (const std::wstring& name : names) m_list.AddString(name.c_str());
    m_list.SetCurSel(0);
}

void CContentPage::SetRunning(bool isRunning)
{
    m_isRunning = isRunning;
    m_buttonStart.SetWindowText(isRunning ? _T("끝내기") : _T("시작"));
    m_list.EnableWindow(!isRunning);
}

void CContentPage::SetMessage(const std::wstring& text)
{
    if (m_text == text.c_str()) return; // 같은 글이면 다시 그리지 않아 깜빡임을 막음
    m_text = text.c_str();
    m_staticText.SetWindowText(m_text);
}

void CContentPage::SetButtons(const std::vector<std::wstring>& names)
{
    for (int32_t i = 0; i < kButtonCount; i++) {
        bool isUsed = i < static_cast<int32_t>(names.size());
        if (isUsed) m_buttons[i].SetWindowText(names[i].c_str());
        m_buttons[i].ShowWindow(isUsed ? SW_SHOW : SW_HIDE);
    }
}

void CContentPage::OnStart()
{
    if (m_isRunning) { if (m_callback.onStop) m_callback.onStop(); }
    else if (m_list.GetCurSel() >= 0 && m_callback.onStart) m_callback.onStart(m_list.GetCurSel());
}

void CContentPage::OnButton(UINT id)
{
    if (m_callback.onButton) m_callback.onButton(id - FirstButton);
}
