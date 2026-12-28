#include <pch.h>
#include "CWorldPage.h"
#include <algorithm>

#pragma region 범례

BEGIN_MESSAGE_MAP(CLegend, CWnd)
    ON_WM_PAINT()
    ON_WM_ERASEBKGND()
    ON_WM_LBUTTONDOWN()
END_MESSAGE_MAP()

// 범례 창 생성
bool CLegend::Create(CWnd* parent, UINT id)
{
    return CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_HAND)), _T(""),
        WS_CHILD | WS_VISIBLE, CRect(0, 0, 10, 10), parent, id) == TRUE;
}

// 등급마다 색 상자와 이름을 한 줄씩 그림
void CLegend::OnPaint()
{
    CPaintDC paintDc(this);
    CRect client;
    GetClientRect(client);

    // 깜빡이지 않게 다른 곳에 그린 뒤 옮김
    CDC memoryDc;
    memoryDc.CreateCompatibleDC(&paintDc);
    CBitmap bitmap;
    bitmap.CreateCompatibleBitmap(&paintDc, (std::max)(client.Width(), 1), (std::max)(client.Height(), 1));
    CBitmap* oldBitmap = memoryDc.SelectObject(&bitmap);
    memoryDc.FillSolidRect(client, GetSysColor(COLOR_BTNFACE));
    CFont* oldFont = m_font ? memoryDc.SelectObject(m_font) : nullptr;
    memoryDc.SetBkMode(TRANSPARENT);

    for (int32_t i = 0; i < static_cast<int32_t>(m_rows.size()); i++) {
        const Row& row = m_rows[i];
        CRect line(0, i * m_rowHeight, client.Width(), (i + 1) * m_rowHeight);
        CRect box(line);
        box.DeflateRect(2, 2);
        box.right = box.left + m_rowHeight * 3 / 2;

        // 색 상자: 숨긴 등급은 테두리만
        CBrush brush;
        CBrush frameBrush(RGB(120, 120, 120));
        if (row.isHatched) brush.CreateHatchBrush(HS_BDIAGONAL, RGB(90, 90, 90));
        else               brush.CreateSolidBrush(row.color);
        memoryDc.SetBkColor(row.color);
        if (row.isHatched) memoryDc.SetBkMode(OPAQUE); // 빗금 사이를 등급 색으로 채움
        if (row.isShown)   memoryDc.FillRect(box, &brush);
        memoryDc.SetBkMode(TRANSPARENT);
        memoryDc.FrameRect(box, &frameBrush);

        // 이름
        line.left = box.right + m_rowHeight / 3;
        memoryDc.SetTextColor(GetSysColor(row.isShown ? COLOR_BTNTEXT : COLOR_GRAYTEXT));
        memoryDc.DrawText(CString(row.name.c_str()) + (row.isShown ? _T("") : _T(" (숨김)")), line,
            DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    paintDc.BitBlt(0, 0, client.Width(), client.Height(), &memoryDc, 0, 0, SRCCOPY);
    if (oldFont) memoryDc.SelectObject(oldFont);
    memoryDc.SelectObject(oldBitmap);
}

// 누른 줄의 등급을 숨기거나 다시 보이게 알림
void CLegend::OnLButtonDown(UINT flags, CPoint point)
{
    int32_t index = point.y / (std::max)(m_rowHeight, 1);
    if (index >= 0 && index < static_cast<int32_t>(m_rows.size()) && m_onToggle) m_onToggle(index, !m_rows[index].isShown);
}
#pragma endregion

BEGIN_MESSAGE_MAP(CWorldPage, CWnd)
    ON_WM_HSCROLL()
    ON_CONTROL_RANGE(BN_CLICKED, CWorldPage::Globe, CWorldPage::SecondAction, &CWorldPage::OnButton)
    ON_CLBN_CHKCHANGE(CWorldPage::List, &CWorldPage::OnListCheck)
    ON_LBN_SELCHANGE(CWorldPage::List, &CWorldPage::OnListSelect)
    ON_CBN_SELCHANGE(CWorldPage::Field, &CWorldPage::OnField)
END_MESSAGE_MAP()

// 탭 창 생성
bool CWorldPage::Create(CWnd* parent, UINT id)
{
    return CWnd::Create(AfxRegisterWndClass(CS_HREDRAW | CS_VREDRAW, ::LoadCursor(nullptr, IDC_ARROW), (HBRUSH)(COLOR_BTNFACE + 1)), _T(""),
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, CRect(0, 0, 10, 10), parent, id) == TRUE;
}

// 탭 안의 단추, 슬라이더, 목록, 범례 생성. 위치는 Resize에서 정함
void CWorldPage::CreateTabControls()
{
    // 단추 (Control 순서)
    const LPCTSTR names[kButtonCount] = {
        _T("지구로 보기"), _T("부근 건물 갱신"), _T("거리 재기"), _T("일조 시간"), _T("고른 건물 숨기기"), _T("숨긴 건물 보이기"),
        _T("레이어"), _T("지구 표현"), _T("건물 색"), _T("위로"), _T("아래로")
    };
    for (int32_t i = 0; i < kButtonCount; i++)
        m_buttons[i].Create(names[i], WS_CHILD | WS_VISIBLE | BS_MULTILINE | (IsToggle(Globe + i) ? BS_AUTOCHECKBOX | BS_PUSHLIKE : BS_PUSHBUTTON),
            CRect(0, 0, 10, 10), this, Globe + i);

    // 날짜와 시각
    m_staticHour.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, CRect(0, 0, 10, 10), this, HourText);
    m_staticDate.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, CRect(0, 0, 10, 10), this, DateText);
    m_sliderHour.Create(WS_CHILD | WS_VISIBLE | TBS_NOTICKS, CRect(0, 0, 10, 10), this, Hour);
    m_sliderHour.SetRange(0, 24 * 6); // 10분 간격
    m_sliderHour.SetPos(14 * 6);      // 14시
    m_sliderDate.Create(WS_CHILD | WS_VISIBLE | TBS_NOTICKS, CRect(0, 0, 10, 10), this, Date);
    m_sliderDate.SetRange(1, 365);
    m_sliderDate.SetPos(266);         // 9월 23일

    // 건물 색칠 (BuildingField와 같은 순서)
    m_comboField.Create(WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, CRect(0, 0, 10, 200), this, Field);
    for (LPCTSTR name : { _T("건물 색: 기본"), _T("건물 색: 높이"), _T("건물 색: 용도"), _T("건물 색: 사용승인 연도"),
                          _T("건물 색: 층수"), _T("건물 색: 구조"), _T("건물 색: 연면적") })
        m_comboField.AddString(name);
    m_comboField.SetCurSel(0);

    // 범례: 줄 번호 * 2 + 보임 여부를 하나의 값으로 전달
    m_legend.Create(this, Legend);
    m_legend.m_onToggle = [this](int32_t index, bool isShown) { if (m_callback.onChange) m_callback.onChange(Legend, index * 2 + (isShown ? 1 : 0)); };

    // 켜고 끄는 목록과 불투명한 정도
    m_list.Create(WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY | LBS_HASSTRINGS | LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT,
        CRect(0, 0, 10, 10), this, List);
    m_staticOpacity.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE, CRect(0, 0, 10, 10), this, OpacityText);
    m_sliderOpacity.Create(WS_CHILD | WS_VISIBLE | TBS_NOTICKS, CRect(0, 0, 10, 10), this, Opacity);
    m_sliderOpacity.SetRange(0, 100);

    m_staticInfo.Create(_T(""), WS_CHILD | WS_VISIBLE | SS_LEFT, CRect(0, 0, 10, 10), this, Info);
    UpdateTimeText();
    SelectSection(LayerSection);
}

// 건물 갱신 단추를 진행 중 표시로 바꾸거나 되돌림
void CWorldPage::SetRebuilding(bool isRunning)
{
    CButton& button = m_buttons[Rebuild - Globe];
    button.EnableWindow(!isRunning);
    button.SetWindowText(isRunning ? _T("갱신 중...") : _T("부근 건물 갱신"));
}

// 위에서부터 차례로 컨트롤 배치
void CWorldPage::Resize(UISize& uiSize)
{
    const int32_t width     = uiSize.buttonWidth;
    const int32_t halfWidth = (width - uiSize.marginY) / 2; // 두 개씩 놓는 단추의 너비
    const int32_t height    = uiSize.buttonHeight * 4 / 5;
    const int32_t heightGap = height + uiSize.marginY / 2;
    const int32_t smallFontSize = (std::max)(11, uiSize.fontSize * 2 / 3);
    const int32_t rowHeight     = smallFontSize * 3 / 2;    // 작은 글자 한 줄
    const int32_t textWidth     = width * 2 / 5;            // 슬라이더 왼쪽 글의 너비
    int32_t y = 0;

    // first ~ last 단추를 두 개씩 한 줄에 놓음
    auto placeButtons = [&](int32_t first, int32_t last) {
        for (int32_t i = first; i <= last; i++) {
            const bool isLeft = (i - first) % 2 == 0;
            m_buttons[i - Globe].MoveWindow(isLeft ? 0 : width - halfWidth, y, halfWidth, height);
            if (!isLeft || i == last) y += heightGap;
        }
        y += uiSize.marginY / 2;
    };
    placeButtons(Globe, Rebuild);

    // 날짜와 시각
    m_staticDate.MoveWindow(0, y, textWidth, rowHeight * 3 / 2);
    m_sliderDate.MoveWindow(textWidth, y, width - textWidth, rowHeight * 3 / 2);
    y += rowHeight * 3 / 2;
    m_staticHour.MoveWindow(0, y, textWidth, rowHeight * 3 / 2);
    m_sliderHour.MoveWindow(textWidth, y, width - textWidth, rowHeight * 3 / 2);
    y += rowHeight * 3 / 2 + uiSize.marginY;
    placeButtons(Measure, ShowHidden);

    // 폰트
    if (uiSize.isFontChanged) {
        auto createFont = [](CFont& font, int32_t size) {
            font.DeleteObject();
            font.CreateFont(-size, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, _T("Segoe UI"));
        };
        createFont(m_fontButton, (std::max)(11, uiSize.fontSize * 3 / 4));
        createFont(m_fontSmall, smallFontSize);
        for (CButton& button : m_buttons) button.SetFont(&m_fontButton);
        for (CWnd* control : std::initializer_list<CWnd*>{ &m_staticHour, &m_staticDate, &m_comboField, &m_staticInfo, &m_list, &m_staticOpacity }) control->SetFont(&m_fontSmall);
    }

    // 묶음을 고르는 단추 세 개
    for (int32_t i = 0; i < 3; i++) m_buttons[LayerSection + i - Globe].MoveWindow(width * i / 3, y, width * (i + 1) / 3 - width * i / 3, height);
    y += heightGap;
    const int32_t sectionTop = y; // 세 묶음이 같은 자리를 씀

    // 레이어와 지구 표현
    m_list.SetItemHeight(0, rowHeight);
    m_list.MoveWindow(0, y, width, rowHeight * 9);
    y += rowHeight * 9 + uiSize.marginY;
    placeButtons(FirstAction, SecondAction);
    m_staticOpacity.MoveWindow(0, y, textWidth, rowHeight * 3 / 2);
    m_sliderOpacity.MoveWindow(textWidth, y, width - textWidth, rowHeight * 3 / 2);
    const int32_t listBottom = y + rowHeight * 3 / 2 + uiSize.marginY;
    y = sectionTop;

    // 건물 색칠과 범례
    m_comboField.MoveWindow(0, y, width, rowHeight * 12);
    CRect comboRect;
    m_comboField.GetWindowRect(comboRect); // 펼치기 전 높이
    y += comboRect.Height() + uiSize.marginY;
    m_legend.SetLayout(&m_fontSmall, rowHeight);
    m_legend.MoveWindow(0, y, width, rowHeight * 8);
    y = (std::max)(y + rowHeight * 8 + uiSize.marginY, listBottom);

    // 남은 자리는 안내문
    m_staticInfo.MoveWindow(0, y, width, (std::max)(10, uiSize.clientHeight - y - uiSize.buttonHeight * 3 / 2));
}

// 화면 상태를 단추와 슬라이더에 반영
void CWorldPage::SetValue(Control id, int32_t value)
{
    if (id >= Globe && id <= ShowHidden && IsToggle(id)) m_buttons[id - Globe].SetCheck(value ? BST_CHECKED : BST_UNCHECKED);
    if (id == Hour)  m_sliderHour.SetPos(value);
    if (id == Date)  m_sliderDate.SetPos(value);
    if (id == Field) m_comboField.SetCurSel(value);
    if (id == Hour || id == Date) UpdateTimeText();
}

// 아래쪽 안내문 교체
void CWorldPage::SetInfo(const CString& text)
{
    if (text == m_infoText) return; // 같은 글이면 다시 그리지 않아 깜빡임을 막음
    m_infoText = text;
    m_staticInfo.SetWindowText(text);
}

// 슬라이더 위치를 시각과 날짜 글로 표시
void CWorldPage::UpdateTimeText()
{
    CString text;
    text.Format(_T("시각 %02d:%02d"), m_sliderHour.GetPos() / 6, m_sliderHour.GetPos() % 6 * 10);
    m_staticHour.SetWindowText(text);

    // 1월 1일부터 센 날을 월과 일로
    const int32_t daysInMonth[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int32_t month = 0;
    int32_t day   = m_sliderDate.GetPos();
    while (month < 11 && day > daysInMonth[month]) day -= daysInMonth[month++];
    text.Format(_T("날짜 %d월 %d일"), month + 1, day);
    m_staticDate.SetWindowText(text);
}

// 콜백 전달. 눌린 채로 있는 단추는 체크 여부, 나머지는 1
void CWorldPage::OnButton(UINT id)
{
    // 이 탭 안에서 처리하는 단추
    if (id >= LayerSection && id <= StyleSection) { SelectSection(static_cast<Control>(id)); return; }
    if (id == FirstAction || id == SecondAction) {
        if (m_section == EarthSection) {
            if (m_callback.onEarthShow) m_callback.onEarthShow(-1, id == FirstAction);
            return;
        }
        const int32_t target = m_selected + (id == FirstAction ? -1 : 1); // 옮긴 뒤의 자리
        if (target < 0 || target >= static_cast<int32_t>(m_layers.size())) return;
        const int32_t index = m_selected;
        m_selected = target; // 옮긴 레이어를 계속 고른 채로 둠
        if (m_callback.onLayerMove) m_callback.onLayerMove(index, index - target);
        return;
    }
    if (m_callback.onChange) m_callback.onChange(id, IsToggle(id) ? m_buttons[id - Globe].GetCheck() == BST_CHECKED : 1);
}

// 고른 묶음의 컨트롤만 보임
void CWorldPage::SelectSection(Control section)
{
    m_section = section;
    for (int32_t id = LayerSection; id <= StyleSection; id++) m_buttons[id - Globe].SetCheck(id == section ? BST_CHECKED : BST_UNCHECKED);
    const bool isStyle = section == StyleSection, isLayer = section == LayerSection;
    m_comboField.ShowWindow(isStyle ? SW_SHOW : SW_HIDE);
    m_legend.ShowWindow(isStyle ? SW_SHOW : SW_HIDE);
    m_list.ShowWindow(isStyle ? SW_HIDE : SW_SHOW);
    for (int32_t id : { FirstAction, SecondAction }) m_buttons[id - Globe].ShowWindow(isStyle ? SW_HIDE : SW_SHOW);
    m_sliderOpacity.ShowWindow(isLayer ? SW_SHOW : SW_HIDE);
    m_staticOpacity.ShowWindow(isLayer ? SW_SHOW : SW_HIDE);
    m_buttons[FirstAction - Globe].SetWindowText(isLayer ? _T("위로") : _T("모두 켜기"));
    m_buttons[SecondAction - Globe].SetWindowText(isLayer ? _T("아래로") : _T("모두 끄기"));
    if (!isStyle) UpdateList();
}

void CWorldPage::SetLayers(std::vector<ListRow> rows)
{
    if (rows == m_layers) return;
    m_layers = std::move(rows);
    m_selected = std::clamp(m_selected, 0, (std::max)(0, static_cast<int32_t>(m_layers.size()) - 1));
    if (m_section == LayerSection) UpdateList();
}

void CWorldPage::SetEarth(std::vector<ListRow> rows)
{
    if (rows == m_earth) return;
    m_earth = std::move(rows);
    if (m_section == EarthSection) UpdateList();
}

// 이름이 그대로면 체크만 고쳐 깜빡임을 막음
void CWorldPage::UpdateList()
{
    const std::vector<ListRow>& rows = m_section == EarthSection ? m_earth : m_layers;
    const int32_t count = static_cast<int32_t>(rows.size());
    bool isSame = m_list.GetCount() == count;
    for (int32_t i = 0; i < count && isSame; i++) {
        CString name;
        m_list.GetText(i, name);
        isSame = name == rows[i].name.c_str();
    }
    if (!isSame) {
        m_list.SetRedraw(FALSE);
        m_list.ResetContent();
        for (const ListRow& row : rows) m_list.AddString(row.name.c_str());
        m_list.SetRedraw(TRUE);
        m_list.Invalidate();
    }
    for (int32_t i = 0; i < count; i++) if ((m_list.GetCheck(i) == BST_CHECKED) != rows[i].isShown) m_list.SetCheck(i, rows[i].isShown ? BST_CHECKED : BST_UNCHECKED);
    if (m_section == LayerSection) m_list.SetCurSel(m_selected);
    UpdateOpacity();
}

void CWorldPage::UpdateOpacity()
{
    const int32_t opacity = m_selected < static_cast<int32_t>(m_layers.size()) ? m_layers[m_selected].opacity : -1;
    m_sliderOpacity.EnableWindow(opacity >= 0);
    m_sliderOpacity.SetPos(opacity >= 0 ? opacity : 100);
    CString text;
    if (opacity >= 0) text.Format(_T("불투명 %d%%"), opacity);
    else text = _T("불투명 -"); // 건물은 켜고 끄기만 함
    m_staticOpacity.SetWindowText(text);
}

// 체크가 바뀐 줄을 찾아 전달. Ctrl을 누르고 있으면 다른 배경 지도를 끄지 않고 겹침
void CWorldPage::OnListCheck()
{
    const std::vector<ListRow>& rows = m_section == EarthSection ? m_earth : m_layers;
    for (int32_t i = 0; i < static_cast<int32_t>(rows.size()); i++) {
        const bool isShown = m_list.GetCheck(i) == BST_CHECKED;
        if (isShown == rows[i].isShown) continue;
        if (m_section == LayerSection) {
            m_selected = i;
            UpdateOpacity();
            if (m_callback.onLayerShow) m_callback.onLayerShow(i, isShown, GetKeyState(VK_CONTROL) < 0);
        }
        else if (m_callback.onEarthShow) m_callback.onEarthShow(i, isShown);
        UpdateList(); // 바꾸지 못했으면 체크를 되돌림
        return; // 콜백이 rows를 바꿈
    }
}

// 고른 레이어의 불투명한 정도를 보임
void CWorldPage::OnListSelect()
{
    if (m_section != LayerSection || m_list.GetCurSel() < 0) return;
    m_selected = m_list.GetCurSel();
    UpdateOpacity();
}

// 건물 색 목록에서 고른 번호 전달
void CWorldPage::OnField()
{
    if (m_callback.onChange) m_callback.onChange(Field, m_comboField.GetCurSel());
}

// 움직인 슬라이더의 값 전달
void CWorldPage::OnHScroll(UINT nSBCode, UINT nPos, CScrollBar* pScrollBar)
{
    for (CSliderCtrl* slider : { &m_sliderHour, &m_sliderDate }) {
        if (!pScrollBar || pScrollBar->GetSafeHwnd() != slider->GetSafeHwnd()) continue;
        UpdateTimeText();
        if (m_callback.onChange) m_callback.onChange(slider == &m_sliderHour ? Hour : Date, slider->GetPos());
    }
    if (pScrollBar && pScrollBar->GetSafeHwnd() == m_sliderOpacity.GetSafeHwnd() && m_callback.onLayerOpacity)
        m_callback.onLayerOpacity(m_selected, m_sliderOpacity.GetPos());
    CWnd::OnHScroll(nSBCode, nPos, pScrollBar);
}
