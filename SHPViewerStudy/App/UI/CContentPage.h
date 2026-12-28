#pragma once
#include "framework.h"
#include "UIState.h"
#include <functional>
#include <string>
#include <vector>

struct ContentPageCallbacks
{
    std::function<void(int32_t index, const std::vector<int32_t>& choices)> onStart; // 목록에서 고른 콘텐츠 시작. choices: 설정마다 고른 번호
    std::function<void()>              onStop;   // 실행 중인 콘텐츠 끝내기
    std::function<void(int32_t index)> onButton; // 콘텐츠가 만든 단추
};

// 콘텐츠 탭: 목록에서 골라 시작하고, 콘텐츠가 보내는 글과 단추를 보여 준다
class CContentPage : public CWnd
{
public:
    enum Control { List = 5100, Start, Text, FirstButton, FirstOption = FirstButton + 10 };
    static constexpr int32_t kButtonCount = 5; // 콘텐츠가 쓸 수 있는 단추 수
    static constexpr int32_t kOptionCount = 4; // 콘텐츠가 쓸 수 있는 설정 수
    struct Option // 시작하기 전에 고르는 설정
    {
        std::vector<std::wstring> choices; // 목록에 보이는 글
        int32_t choice;                    // 고른 번호
    };
    struct Row    // 콘텐츠 하나
    {
        std::wstring name;
        std::vector<Option> options;
    };

    bool Create(CWnd* parent, UINT id);
    void CreateTabControls();
    void Resize(UISize& uiSize);
    void SetCallbacks(const ContentPageCallbacks& callback) { m_callback = callback; }
    void SetList(std::vector<Row> rows);                     // 고를 수 있는 콘텐츠
    void SetRunning(bool isRunning);                         // 실행 중에는 목록을 막고 시작 단추를 끝내기로
    void SetMessage(const std::wstring& text);               // 콘텐츠가 보낸 글
    void SetButtons(const std::vector<std::wstring>& names); // 이름을 준 만큼만 단추를 보임

private:
    ContentPageCallbacks m_callback;
    CListBox m_list;                  // 콘텐츠 목록
    CButton  m_buttonStart;           // 시작 / 끝내기
    CButton  m_buttons[kButtonCount]; // 콘텐츠가 만든 단추
    CComboBox m_comboOptions[kOptionCount]; // 고른 콘텐츠의 설정. 실행 중에는 단추가 이 자리를 씀
    std::vector<Row> m_rows;          // 콘텐츠마다 이름과 고른 설정
    CStatic  m_staticText;            // 콘텐츠가 보낸 글
    CFont    m_fontSmall;             // 시작 단추를 뺀 나머지 글꼴
    CString  m_text;                  // 지금 보이는 글
    bool     m_isRunning = false;     // 콘텐츠가 실행 중인지

    void UpdateOptions();             // 고른 콘텐츠의 설정을 보임
    afx_msg void OnSelect() { UpdateOptions(); }
    afx_msg void OnOption(UINT id);
    afx_msg void OnStart();
    afx_msg void OnButton(UINT id);
    DECLARE_MESSAGE_MAP()
};
