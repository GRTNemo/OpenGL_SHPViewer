#include <pch.h>
#include "CContentPage.h"

BEGIN_MESSAGE_MAP(CContentPage, CWnd)
    ON_BN_CLICKED(CContentPage::Start, &CContentPage::OnStart)
    ON_LBN_DBLCLK(CContentPage::List,  &CContentPage::OnStart)
    ON_LBN_SELCHANGE(CContentPage::List, &CContentPage::OnSelect)
    ON_CONTROL_RANGE(CBN_SELCHANGE, CContentPage::FirstOption, CContentPage::FirstOption + CContentPage::kOptionCount - 1, &CContentPage::OnOption)
    ON_CONTROL_RANGE(BN_CLICKED, CContentPage::FirstButton, CContentPage::FirstButton + CContentPage::kButtonCount - 1, &CContentPage::OnButton)
END_MESSAGE_MAP()

// 탭 창 생성
bool CContentPage::Create(CWnd* parent, UINT id)
{
    return CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1)), _T(""),
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, CRect(0, 0, 10, 10), parent, id) == TRUE;
}

// 탭 안의 목록, 단추, 글 생성. 위치는 Resize에서 정함
void CContentPage::CreateTabControls()
{
    m_list.Create(WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, CRect(0, 0, 10, 10), this, List);
    m_buttonStart.Create(_T("시작"), WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, CRect(0, 0, 10, 10), this, Start);
    m_staticText.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_LEFT, CRect(0, 0, 10, 10), this, Text);

    // 콘텐츠 단추는 SetButtons로 이름을 받을 때까지 숨김
    for (int32_t i = 0; i < kButtonCount; i++)
        m_buttons[i].Create(_T(""), WS_CHILD | BS_PUSHBUTTON | BS_MULTILINE, CRect(0, 0, 10, 10), this, FirstButton + i);
    for (int32_t i = 0; i < kOptionCount; i++)
        m_comboOptions[i].Create(WS_CHILD | WS_VSCROLL | CBS_DROPDOWNLIST, CRect(0, 0, 10, 200), this, FirstOption + i);
}

// 위에서부터 차례로 컨트롤 배치
void CContentPage::Resize(UISize& uiSize)
{
    int32_t btnHeightGap = uiSize.buttonHeight + uiSize.marginY;
    int32_t y = 0;
    m_list.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight * 3);
    y += uiSize.buttonHeight * 3 + uiSize.marginY;
    m_buttonStart.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight);
    y += btnHeightGap + uiSize.marginY;
    for (int32_t i = 0; i < kOptionCount; i++) m_comboOptions[i].MoveWindow(0, y + btnHeightGap * i, uiSize.buttonWidth, uiSize.buttonHeight * 6);
    for (CButton& button : m_buttons) {
        button.MoveWindow(0, y, uiSize.buttonWidth, uiSize.buttonHeight);
        y += btnHeightGap;
    }
    m_staticText.MoveWindow(0, y, uiSize.buttonWidth, (std::max)(10, uiSize.clientHeight - y - uiSize.buttonHeight * 2));

    // 폰트
    if (!uiSize.isFontChanged) return;
    m_fontSmall.DeleteObject();
    m_fontSmall.CreateFont(-(std::max)(12, uiSize.fontSize * 3 / 4), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, _T("Segoe UI"));
    m_list.SetFont(&m_fontSmall);
    m_staticText.SetFont(&m_fontSmall);
    m_buttonStart.SetFont(&uiSize.font);
    for (CButton& button : m_buttons) button.SetFont(&m_fontSmall);
    for (CComboBox& combo : m_comboOptions) combo.SetFont(&m_fontSmall);
}

// 콘텐츠 목록을 채우고 첫 번째를 고름
void CContentPage::SetList(std::vector<Row> rows)
{
    m_rows = std::move(rows);
    m_list.ResetContent();
    for (const Row& row : m_rows) m_list.AddString(row.name.c_str());
    m_list.SetCurSel(0);
    UpdateOptions();
}

// 고른 콘텐츠의 설정 목록. 실행 중이거나 쓰지 않는 것은 숨김
void CContentPage::UpdateOptions()
{
    const int32_t index = m_list.GetCurSel();
    const size_t  count = !m_isRunning && index >= 0 && index < static_cast<int32_t>(m_rows.size()) ? m_rows[index].options.size() : 0;
    for (size_t i = 0; i < kOptionCount; i++) {
        CComboBox& combo = m_comboOptions[i];
        combo.ShowWindow(i < count ? SW_SHOW : SW_HIDE);
        if (i >= count) continue;
        combo.ResetContent();
        for (const std::wstring& choice : m_rows[index].options[i].choices) combo.AddString(choice.c_str());
        combo.SetCurSel(m_rows[index].options[i].choice);
    }
}

// 고른 설정을 콘텐츠마다 기억
void CContentPage::OnOption(UINT id)
{
    const int32_t index = m_list.GetCurSel(), option = id - FirstOption;
    if (index >= 0 && option < static_cast<int32_t>(m_rows[index].options.size())) m_rows[index].options[option].choice = m_comboOptions[option].GetCurSel();
}

// 실행 중에는 다른 콘텐츠를 고르지 못하게 목록을 막음
void CContentPage::SetRunning(bool isRunning)
{
    m_isRunning = isRunning;
    m_buttonStart.SetWindowText(isRunning ? _T("끝내기") : _T("시작"));
    m_list.EnableWindow(!isRunning);
    UpdateOptions();
}

// 콘텐츠가 보낸 글 표시
void CContentPage::SetMessage(const std::wstring& text)
{
    if (m_text == text.c_str()) return; // 같은 글이면 다시 그리지 않아 깜빡임을 막음
    m_text = text.c_str();
    m_staticText.SetWindowText(m_text);
}

// 이름을 준 만큼 단추를 보이고 나머지는 숨김
void CContentPage::SetButtons(const std::vector<std::wstring>& names)
{
    for (int32_t i = 0; i < kButtonCount; i++) {
        bool isUsed = i < static_cast<int32_t>(names.size());
        if (isUsed) m_buttons[i].SetWindowText(names[i].c_str());
        m_buttons[i].ShowWindow(isUsed ? SW_SHOW : SW_HIDE);
    }
}

// 시작 단추나 목록 두 번 누르기: 실행 중이면 끝내고, 아니면 고른 콘텐츠를 시작
void CContentPage::OnStart()
{
    if (m_isRunning) {
        if (m_callback.onStop) m_callback.onStop();
    }
    else if (m_list.GetCurSel() >= 0 && m_callback.onStart) {
        std::vector<int32_t> choices;
        for (const Option& option : m_rows[m_list.GetCurSel()].options) choices.push_back(option.choice);
        m_callback.onStart(m_list.GetCurSel(), choices);
    }
}

// 콘텐츠가 만든 단추의 번호(0부터) 전달
void CContentPage::OnButton(UINT id)
{
    if (m_callback.onButton) m_callback.onButton(id - FirstButton);
}
