#pragma once
#include "framework.h"
#include "UIState.h"
#include <functional>
#include <string>
#include <vector>

struct ContentPageCallbacks
{
    std::function<void(int32_t index)> onStart;  // 목록에서 고른 콘텐츠 시작
    std::function<void()> onStop;
    std::function<void(int32_t index)> onButton; // 콘텐츠가 만든 단추
};

// 콘텐츠 탭: 목록에서 골라 시작하고, 콘텐츠가 보내는 글과 단추를 보여 준다
class CContentPage : public CWnd
{
public:
    enum Control { List = 5100, Start, Text, FirstButton };
    static constexpr int32_t kButtonCount = 5;

    bool Create(CWnd* parent, UINT id);
    void CreateTabControls();
    void Resize(UISize& uiSize);
    void SetCallbacks(const ContentPageCallbacks& callback) { m_callback = callback; }
    void SetList(const std::vector<std::wstring>& names);
    void SetRunning(bool isRunning);
    void SetMessage(const std::wstring& text);
    void SetButtons(const std::vector<std::wstring>& names);

private:
    ContentPageCallbacks m_callback;
    CListBox m_list;
    CButton  m_buttonStart, m_buttons[kButtonCount];
    CStatic  m_staticText;
    CFont    m_fontSmall;
    CString  m_text;
    bool     m_isRunning = false;

    afx_msg void OnStart();
    afx_msg void OnButton(UINT id);
    DECLARE_MESSAGE_MAP()
};
