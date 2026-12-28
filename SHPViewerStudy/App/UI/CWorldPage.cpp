#include <pch.h>
#include "CWorldPage.h"

#pragma region 범례

BEGIN_MESSAGE_MAP(CLegend, CWnd)
    ON_WM_PAINT()
    ON_WM_ERASEBKGND()
    ON_WM_LBUTTONDOWN()
END_MESSAGE_MAP()

bool CLegend::Create(CWnd* parent, UINT id)
{
    return CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_HAND)), _T(""), WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id) == TRUE;
}

void CLegend::OnPaint()
{
    CPaintDC paint(this);
    CRect client; GetClientRect(client);
    CDC dc; dc.CreateCompatibleDC(&paint); // 깜빡이지 않게 다른 곳에 그린 뒤 옮김
    CBitmap bitmap; bitmap.CreateCompatibleBitmap(&paint, (std::max)(client.Width(), 1), (std::max)(client.Height(), 1));
    CBitmap* oldBitmap = dc.SelectObject(&bitmap);
    dc.FillSolidRect(client, GetSysColor(COLOR_BTNFACE));
    CFont* oldFont = m_font ? dc.SelectObject(m_font) : nullptr;
    dc.SetBkMode(TRANSPARENT);
    for (int32_t i = 0; i < static_cast<int32_t>(m_rows.size()); i++) {
        const Row& row = m_rows[i];
        CRect line(0, i * m_rowHeight, client.Width(), (i + 1) * m_rowHeight), box(line);
        box.DeflateRect(2, 2); box.right = box.left + m_rowHeight * 3 / 2;
        CBrush brush, frame(RGB(120, 120, 120));
        if (row.isHatched) brush.CreateHatchBrush(HS_BDIAGONAL, RGB(90, 90, 90)); else brush.CreateSolidBrush(row.color);
        dc.SetBkColor(row.color);
        if (row.isHatched) dc.SetBkMode(OPAQUE);
        if (row.isShown) dc.FillRect(box, &brush);
        dc.SetBkMode(TRANSPARENT);
        dc.FrameRect(box, &frame);
        line.left = box.right + m_rowHeight / 3;
        dc.SetTextColor(GetSysColor(row.isShown ? COLOR_BTNTEXT : COLOR_GRAYTEXT));
        dc.DrawText(CString(row.name.c_str()) + (row.isShown ? _T("") : _T(" (숨김)")), line, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    paint.BitBlt(0, 0, client.Width(), client.Height(), &dc, 0, 0, SRCCOPY);
    if (oldFont) dc.SelectObject(oldFont);
    dc.SelectObject(oldBitmap);
}

void CLegend::OnLButtonDown(UINT flags, CPoint point)
{
    int32_t index = point.y / (std::max)(m_rowHeight, 1);
    if (index >= 0 && index < static_cast<int32_t>(m_rows.size()) && m_onToggle) m_onToggle(index, !m_rows[index].isShown);
}
#pragma endregion

BEGIN_MESSAGE_MAP(CWorldPage, CWnd)
    ON_WM_HSCROLL()
    ON_CONTROL_RANGE(BN_CLICKED, CWorldPage::Satellite, CWorldPage::ShowHidden, &CWorldPage::OnButton)
    ON_CBN_SELCHANGE(CWorldPage::Field, &CWorldPage::OnField)
END_MESSAGE_MAP()

bool CWorldPage::Create(CWnd* parent, UINT id)
{
    return CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1)), _T(""), WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, CRect(0, 0, 10, 10), parent, id) == TRUE;
}

void CWorldPage::CreateTabControls()
{
    const LPCTSTR names[kButtonCount] = { _T("위성 사진"), _T("지도"), _T("건물"), _T("그림자"), _T("지구로 보기"), _T("부근 건물 갱신"), _T("거리 재기"), _T("일조 시간"), _T("고른 건물 숨기기"), _T("숨긴 건물 보이기") };
    for (int32_t i = 0; i < kButtonCount; i++) m_buttons[i].Create(names[i], WS_CHILD | WS_VISIBLE | BS_MULTILINE | (IsToggle(Satellite + i) ? BS_AUTOCHECKBOX | BS_PUSHLIKE : BS_PUSHBUTTON), CRect(0, 0, 10, 10), this, Satellite + i);
    m_staticHour.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, CRect(0, 0, 10, 10), this, HourText);
    m_staticDate.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, CRect(0, 0, 10, 10), this, DateText);
    m_sliderHour.Create(WS_CHILD | WS_VISIBLE | TBS_NOTICKS, CRect(0, 0, 10, 10), this, Hour);
    m_sliderHour.SetRange(0, 24 * 6); // 10분 간격
    m_sliderHour.SetPos(14 * 6);
    m_sliderDate.Create(WS_CHILD | WS_VISIBLE | TBS_NOTICKS, CRect(0, 0, 10, 10), this, Date);
    m_sliderDate.SetRange(1, 365);
    m_sliderDate.SetPos(266);
    m_comboField.Create(WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, CRect(0, 0, 10, 200), this, Field);
    for (LPCTSTR name : { _T("건물 색: 기본"), _T("건물 색: 높이"), _T("건물 색: 용도"), _T("건물 색: 사용승인 연도"), _T("건물 색: 층수"), _T("건물 색: 구조"), _T("건물 색: 연면적") }) m_comboField.AddString(name); // BuildingField와 같은 순서
    m_comboField.SetCurSel(0);
    m_legend.Create(this, Legend);
    m_legend.m_onToggle = [this](int32_t index, bool isShown) { if (m_callback.onChange) m_callback.onChange(Legend, index * 2 + (isShown ? 1 : 0)); };
    m_staticInfo.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_LEFT, CRect(0, 0, 10, 10), this, Info);
    UpdateTimeText();
}

void CWorldPage::SetRebuilding(bool isRunning)
{
    CButton& button = m_buttons[Rebuild - Satellite];
    button.EnableWindow(!isRunning);
    button.SetWindowText(isRunning ? _T("갱신 중...") : _T("부근 건물 갱신"));
}

void CWorldPage::Resize(UISize& uiSize)
{
    const int32_t width = uiSize.buttonWidth, half = (width - uiSize.marginY) / 2, height = uiSize.buttonHeight * 4 / 5, gap = height + uiSize.marginY / 2;
    const int32_t smallFont = (std::max)(11, uiSize.fontSize * 2 / 3), row = smallFont * 3 / 2, textWidth = width * 2 / 5;
    int32_t y = 0;
    auto placeButtons = [&](int32_t first, int32_t last) {
        for (int32_t i = first; i <= last; i++) {
            const bool isLeft = (i - first) % 2 == 0;
            m_buttons[i - Satellite].MoveWindow(isLeft ? 0 : width - half, y, half, height);
            if (!isLeft || i == last) y += gap;
        }
        y += uiSize.marginY / 2;
    };
    placeButtons(Satellite, Rebuild);
    m_staticDate.MoveWindow(0, y, textWidth, row * 3 / 2); m_sliderDate.MoveWindow(textWidth, y, width - textWidth, row * 3 / 2); y += row * 3 / 2;
    m_staticHour.MoveWindow(0, y, textWidth, row * 3 / 2); m_sliderHour.MoveWindow(textWidth, y, width - textWidth, row * 3 / 2); y += row * 3 / 2 + uiSize.marginY;
    placeButtons(Measure, ShowHidden);

    if (uiSize.isFontChanged) {
        auto create = [](CFont& font, int32_t size) { font.DeleteObject(); font.CreateFont(-size, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, _T("Segoe UI")); };
        create(m_fontButton, (std::max)(11, uiSize.fontSize * 3 / 4)); create(m_fontSmall, smallFont);
        for (CButton& button : m_buttons) button.SetFont(&m_fontButton);
        for (CWnd* text : std::initializer_list<CWnd*>{ &m_staticHour, &m_staticDate, &m_comboField, &m_staticInfo }) text->SetFont(&m_fontSmall);
    }
    m_comboField.MoveWindow(0, y, width, row * 12);
    CRect combo; m_comboField.GetWindowRect(combo); // 펼치기 전 높이
    y += combo.Height() + uiSize.marginY;
    m_legend.SetLayout(&m_fontSmall, row);
    m_legend.MoveWindow(0, y, width, row * 8); y += row * 8 + uiSize.marginY;
    m_staticInfo.MoveWindow(0, y, width, (std::max)(10, uiSize.clientHeight - y - uiSize.buttonHeight * 3 / 2));
}

void CWorldPage::SetValue(Control id, int32_t value)
{
    if (id >= Satellite && id <= ShowHidden && IsToggle(id)) m_buttons[id - Satellite].SetCheck(value ? BST_CHECKED : BST_UNCHECKED);
    if (id == Hour) m_sliderHour.SetPos(value);
    if (id == Date) m_sliderDate.SetPos(value);
    if (id == Field) m_comboField.SetCurSel(value);
    if (id == Hour || id == Date) UpdateTimeText();
}

void CWorldPage::SetInfo(const CString& text)
{
    if (text == m_infoText) return; // 같은 글이면 다시 그리지 않아 깜빡임을 막음
    m_infoText = text;
    m_staticInfo.SetWindowText(text);
}

void CWorldPage::UpdateTimeText()
{
    CString text;
    text.Format(_T("시각 %02d:%02d"), m_sliderHour.GetPos() / 6, m_sliderHour.GetPos() % 6 * 10);
    m_staticHour.SetWindowText(text);
    const int32_t days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int32_t month = 0, day = m_sliderDate.GetPos();
    while (month < 11 && day > days[month]) day -= days[month++];
    text.Format(_T("날짜 %d월 %d일"), month + 1, day);
    m_staticDate.SetWindowText(text);
}

void CWorldPage::OnButton(UINT id)
{
    if (m_callback.onChange) m_callback.onChange(id, IsToggle(id) ? m_buttons[id - Satellite].GetCheck() == BST_CHECKED : 1);
}

void CWorldPage::OnField() { if (m_callback.onChange) m_callback.onChange(Field, m_comboField.GetCurSel()); }

void CWorldPage::OnHScroll(UINT code, UINT position, CScrollBar* scrollBar)
{
    for (CSliderCtrl* slider : { &m_sliderHour, &m_sliderDate }) {
        if (!scrollBar || scrollBar->GetSafeHwnd() != slider->GetSafeHwnd()) continue;
        UpdateTimeText();
        if (m_callback.onChange) m_callback.onChange(slider == &m_sliderHour ? Hour : Date, slider->GetPos());
    }
    CWnd::OnHScroll(code, position, scrollBar);
}
