#pragma once
#include "types.h"
#include "t9_engine.h"
#include <deque>
#include <mutex>

namespace ds {

constexpr UINT WM_GLOBAL_T9_APPLY = WM_APP + 50;

// System-wide toggleable T9 assistant using WH_KEYBOARD_LL (zero overhead when disabled!).
// Skips own PID (Dynamic Island Notes/Search handle T9 directly with suggestion chips)
// and password managers (KeePass, 1Password, Bitwarden, Windows Logon/Credential UI).
class GlobalT9Hook {
public:
    void Init(HWND targetHwnd, T9Engine* engine);
    void Shutdown();

    void SetEnabled(bool enabled);
    bool IsEnabled() const { return m_enabled; }
    void OnApplyMessage(); // Call from main window proc on WM_GLOBAL_T9_APPLY
    void ResetContext();

    bool IsHookInstalled() const { return m_hook != nullptr; }

private:
    struct PendingEdit {
        int backspaces = 0;
        wchar_t text[64] = {};
        bool pressEnterAfter = false;
    };

    static LRESULT CALLBACK LowLevelKeyProc(int nCode, WPARAM wParam, LPARAM lParam);
    LRESULT HandleKey(WPARAM wParam, const KBDLLHOOKSTRUCT* kb);
    void QueueEdit(int backspaces, const wchar_t* text, bool pressEnterAfter = false);
    static void SendBackspacesAndUnicode(int backspaces, const wchar_t* text, bool pressEnterAfter);
    static bool IsSensitiveForegroundApp();

    bool m_enabled = false;
    HWND m_targetHwnd = nullptr;
    T9Engine* m_engine = nullptr;
    HHOOK m_hook = nullptr;
    DWORD m_ownPid = 0;

    // Rolling typing context
    wchar_t m_wordBuf[40] = {};
    int m_wordLen = 0;
    wchar_t m_sentBuf[256] = {};
    int m_sentLen = 0;
    int m_wordsInSent = 0;
    bool m_prevEndedWithPunct = false;
    bool m_lastWasSpace = false;
    bool m_capNext = false;
    uint64_t m_lastSpaceMs = 0;
    HWND m_lastHwnd = nullptr;

    std::mutex m_queueMutex;
    std::deque<PendingEdit> m_queue;
};

} // namespace ds
