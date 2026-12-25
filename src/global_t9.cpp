#include "global_t9.h"
#include <cwctype>
#include <vector>

namespace ds {

namespace {
constexpr ULONG_PTR kT9InjectedTag = 0x44535439u; // 'DST9'
GlobalT9Hook* g_instance = nullptr;

bool IsWordCharLocal(wchar_t c) {
    return iswalpha(c) || c == L'\u0451' || c == L'\u0401' || c == L'-';
}

bool IsEndPunct(wchar_t c) {
    return c == L'.' || c == L'!' || c == L'?';
}

bool IsAnyPunct(wchar_t c) {
    return c == L',' || c == L'.' || c == L'!' || c == L'?' || c == L';' || c == L':' || c == L'-' || c == L'\u2014' || c == L'(';
}

wchar_t UpperCharLocal(wchar_t c) {
    if (c == L'\u0451') return L'\u0401';
    if (c >= L'a' && c <= L'z') return static_cast<wchar_t>(c - 32);
    if (c >= 0x0430 && c <= 0x044F) return static_cast<wchar_t>(c - 32);
    return static_cast<wchar_t>(towupper(c));
}

bool ContainsI(const wchar_t* hay, const wchar_t* needle) {
    if (!hay || !needle) return false;
    size_t nl = wcslen(needle);
    for (const wchar_t* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nl && p[i] && towlower(p[i]) == towlower(needle[i])) ++i;
        if (i == nl) return true;
    }
    return false;
}
} // namespace

void GlobalT9Hook::Init(HWND targetHwnd, T9Engine* engine) {
    m_targetHwnd = targetHwnd;
    m_engine = engine;
    m_ownPid = GetCurrentProcessId();
    g_instance = this;
}

void GlobalT9Hook::Shutdown() {
    SetEnabled(false);
    if (g_instance == this) g_instance = nullptr;
}

void GlobalT9Hook::SetEnabled(bool enabled) {
    if (m_enabled == enabled) return;
    m_enabled = enabled;
    ResetContext();
    if (enabled) {
        if (!m_hook) {
            m_hook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyProc, GetModuleHandleW(nullptr), 0);
        }
    } else {
        if (m_hook) {
            UnhookWindowsHookEx(m_hook);
            m_hook = nullptr;
        }
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_queue.clear();
    }
}

void GlobalT9Hook::ResetContext() {
    m_wordBuf[0] = 0;
    m_wordLen = 0;
    m_sentBuf[0] = 0;
    m_sentLen = 0;
    m_wordsInSent = 0;
    m_prevEndedWithPunct = false;
    m_lastWasSpace = false;
    m_capNext = false;
    m_lastSpaceMs = 0;
}

bool GlobalT9Hook::IsSensitiveForegroundApp() {
    HWND fg = GetForegroundWindow();
    if (!fg) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (!pid) return true;
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) return false;
    wchar_t path[MAX_PATH] = {};
    DWORD sz = MAX_PATH;
    bool ok = QueryFullProcessImageNameW(hProc, 0, path, &sz) != FALSE;
    CloseHandle(hProc);
    if (!ok) return false;
    return ContainsI(path, L"keepass") || ContainsI(path, L"1password") ||
           ContainsI(path, L"bitwarden") || ContainsI(path, L"credentialui") ||
           ContainsI(path, L"logonui") || ContainsI(path, L"cmd.exe") ||
           ContainsI(path, L"powershell.exe") || ContainsI(path, L"WindowsTerminal");
}

void GlobalT9Hook::QueueEdit(int backspaces, const wchar_t* text, bool pressEnterAfter) {
    if (!m_targetHwnd) return;
    PendingEdit pe;
    pe.backspaces = backspaces;
    if (text) lstrcpynW(pe.text, text, 64);
    pe.pressEnterAfter = pressEnterAfter;
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        if (m_queue.size() < 8) m_queue.push_back(pe);
    }
    PostMessageW(m_targetHwnd, WM_GLOBAL_T9_APPLY, 0, 0);
}

void GlobalT9Hook::SendBackspacesAndUnicode(int backspaces, const wchar_t* text, bool pressEnterAfter) {
    std::vector<INPUT> inputs;
    int textLen = text ? lstrlenW(text) : 0;
    inputs.reserve(static_cast<size_t>((backspaces + textLen + (pressEnterAfter ? 1 : 0)) * 2));

    auto pushVk = [&](WORD vk) {
        INPUT dn = {};
        dn.type = INPUT_KEYBOARD;
        dn.ki.wVk = vk;
        dn.ki.dwExtraInfo = kT9InjectedTag;
        INPUT up = dn;
        up.ki.dwFlags = KEYEVENTF_KEYUP;
        inputs.push_back(dn);
        inputs.push_back(up);
    };

    for (int i = 0; i < backspaces; ++i) pushVk(VK_BACK);
    for (int i = 0; i < textLen; ++i) {
        INPUT dn = {};
        dn.type = INPUT_KEYBOARD;
        dn.ki.wScan = static_cast<WORD>(text[i]);
        dn.ki.dwFlags = KEYEVENTF_UNICODE;
        dn.ki.dwExtraInfo = kT9InjectedTag;
        INPUT up = dn;
        up.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        inputs.push_back(dn);
        inputs.push_back(up);
    }
    if (pressEnterAfter) pushVk(VK_RETURN);
    if (!inputs.empty()) {
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    }
}

void GlobalT9Hook::OnApplyMessage() {
    std::deque<PendingEdit> local;
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        local.swap(m_queue);
    }
    for (const auto& pe : local) {
        SendBackspacesAndUnicode(pe.backspaces, pe.text, pe.pressEnterAfter);
    }
}

LRESULT CALLBACK GlobalT9Hook::LowLevelKeyProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && g_instance) {
        auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (kb && kb->dwExtraInfo != kT9InjectedTag) {
            LRESULT res = g_instance->HandleKey(wParam, kb);
            if (res != 0) return res;
        }
    }
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

LRESULT GlobalT9Hook::HandleKey(WPARAM wParam, const KBDLLHOOKSTRUCT* kb) {
    if (!m_enabled || !m_engine) return 0;
    if (wParam != WM_KEYDOWN && wParam != WM_SYSKEYDOWN) return 0;

    // Skip modifiers/shortcuts (Ctrl, Alt, Win)
    bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    bool win = ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
    if (ctrl || alt || win) {
        if (kb->vkCode != VK_CONTROL && kb->vkCode != VK_LCONTROL && kb->vkCode != VK_RCONTROL &&
            kb->vkCode != VK_MENU && kb->vkCode != VK_LMENU && kb->vkCode != VK_RMENU &&
            kb->vkCode != VK_SHIFT && kb->vkCode != VK_LSHIFT && kb->vkCode != VK_RSHIFT) {
            ResetContext();
        }
        return 0;
    }

    HWND fg = GetForegroundWindow();
    if (!fg) return 0;
    DWORD fgPid = 0;
    DWORD fgTid = GetWindowThreadProcessId(fg, &fgPid);
    // Let Dynamic Island's own Notes/Search handle T9 directly with live suggestion chips!
    if (fgPid == m_ownPid) return 0;
    if (fg != m_lastHwnd) {
        m_lastHwnd = fg;
        ResetContext();
    }
    if (IsSensitiveForegroundApp()) return 0;

    DWORD vk = kb->vkCode;
    // Navigation / editing keys reset rolling word buffer cleanly
    if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN ||
        vk == VK_HOME || vk == VK_END || vk == VK_DELETE || vk == VK_ESCAPE ||
        vk == VK_TAB || vk == VK_PRIOR || vk == VK_NEXT) {
        ResetContext();
        return 0;
    }
    if (vk == VK_BACK) {
        if (m_wordLen > 0) m_wordBuf[--m_wordLen] = 0;
        if (m_sentLen > 0) m_sentBuf[--m_sentLen] = 0;
        m_lastWasSpace = false;
        return 0;
    }

    uint64_t nowMs = GetTickCount64();

    // --- SPACE: Double-space auto sentence-end (. / ?), typo/layout autocorrect, intro/conjunction auto-comma ---
    if (vk == VK_SPACE) {
        if (m_lastWasSpace && (nowMs - m_lastSpaceMs) < 900ULL && m_sentLen >= 3 && !m_prevEndedWithPunct) {
            wchar_t endP = T9Engine::SentenceEndPunct(m_sentBuf);
            wchar_t out[4] = { endP, L' ', 0, 0 };
            QueueEdit(1, out, false);
            m_sentBuf[0] = 0;
            m_sentLen = 0;
            m_wordsInSent = 0;
            m_prevEndedWithPunct = true;
            m_lastWasSpace = false;
            m_capNext = true;
            return 1; // swallow second space
        }

        if (m_wordLen > 0) {
            // Smart em-dash: " - " -> " — "
            if (m_wordLen == 1 && m_wordBuf[0] == L'-' && m_sentLen > 0 && m_sentBuf[m_sentLen - 1] == L' ') {
                QueueEdit(1, L"\u2014 ", false);
                m_wordBuf[0] = 0;
                m_wordLen = 0;
                m_prevEndedWithPunct = true;
                m_lastWasSpace = true;
                m_lastSpaceMs = nowMs;
                if (m_sentLen + 2 < 250) {
                    m_sentBuf[m_sentLen++] = L'\u2014';
                    m_sentBuf[m_sentLen++] = L' ';
                    m_sentBuf[m_sentLen] = 0;
                }
                return 1; // swallow original space
            }

            wchar_t word[40] = {};
            memcpy(word, m_wordBuf, static_cast<size_t>(m_wordLen) * sizeof(wchar_t));
            word[m_wordLen] = 0;

            wchar_t fixed[48] = {};
            bool didFix = m_engine->AutoCorrect(word, fixed, 48);
            const wchar_t* useWord = didFix ? fixed : word;
            if (!didFix) m_engine->LearnWord(word);

            bool commaBefore = (m_wordsInSent >= 1 && !m_prevEndedWithPunct && T9Engine::NeedsCommaBefore(useWord));
            bool commaAfter = (!commaBefore && T9Engine::NeedsCommaAfterIntro(useWord, m_wordsInSent == 0));

            if (didFix || commaBefore || commaAfter) {
                int bs = m_wordLen + (commaBefore ? 1 : 0);
                wchar_t repl[64] = {};
                if (commaBefore && commaAfter) {
                    swprintf_s(repl, L", %s, ", useWord);
                } else if (commaBefore) {
                    swprintf_s(repl, L", %s ", useWord);
                } else if (commaAfter) {
                    swprintf_s(repl, L"%s, ", useWord);
                } else {
                    swprintf_s(repl, L"%s ", useWord);
                }
                QueueEdit(bs, repl, false);
                m_wordBuf[0] = 0;
                m_wordLen = 0;
                m_wordsInSent++;
                m_prevEndedWithPunct = commaAfter;
                m_lastWasSpace = true;
                m_lastSpaceMs = nowMs;
                if (m_sentLen + lstrlenW(useWord) + 3 < 250) {
                    for (int i = 0; useWord[i]; ++i) m_sentBuf[m_sentLen++] = useWord[i];
                    if (commaAfter) m_sentBuf[m_sentLen++] = L',';
                    m_sentBuf[m_sentLen++] = L' ';
                    m_sentBuf[m_sentLen] = 0;
                }
                return 1; // swallow original space
            }

            // No replacement needed — just advance rolling context cleanly
            if (m_sentLen + m_wordLen + 2 < 250) {
                for (int i = 0; i < m_wordLen; ++i) m_sentBuf[m_sentLen++] = m_wordBuf[i];
                m_sentBuf[m_sentLen++] = L' ';
                m_sentBuf[m_sentLen] = 0;
            }
            m_wordsInSent++;
            m_wordBuf[0] = 0;
            m_wordLen = 0;
            m_prevEndedWithPunct = false;
        }
        m_lastWasSpace = true;
        m_lastSpaceMs = nowMs;
        return 0;
    }

    // --- ENTER: autocorrect last word + auto-add '?' on clear questions ---
    if (vk == VK_RETURN) {
        bool needEdit = false;
        int bs = 0;
        wchar_t repl[64] = {};
        if (m_wordLen > 0) {
            wchar_t word[40] = {};
            memcpy(word, m_wordBuf, static_cast<size_t>(m_wordLen) * sizeof(wchar_t));
            word[m_wordLen] = 0;
            wchar_t fixed[48] = {};
            bool didFix = m_engine->AutoCorrect(word, fixed, 48);
            const wchar_t* useWord = didFix ? fixed : word;
            if (!didFix) m_engine->LearnWord(word);

            wchar_t tmpSent[256] = {};
            lstrcpynW(tmpSent, m_sentBuf, 200);
            int tl = lstrlenW(tmpSent);
            if (tl + lstrlenW(useWord) < 250) wcscat_s(tmpSent, useWord);
            bool addQ = (m_wordsInSent >= 1 && !m_prevEndedWithPunct && T9Engine::IsQuestionSentence(tmpSent));

            if (didFix || addQ) {
                bs = m_wordLen;
                if (addQ) swprintf_s(repl, L"%s?", useWord);
                else lstrcpynW(repl, useWord, 64);
                needEdit = true;
            }
        } else if (m_sentLen >= 4 && !m_prevEndedWithPunct && T9Engine::IsQuestionSentence(m_sentBuf)) {
            bs = m_lastWasSpace ? 1 : 0;
            lstrcpynW(repl, L"?", 64);
            needEdit = true;
        }
        ResetContext();
        if (needEdit) {
            QueueEdit(bs, repl, true);
            return 1; // swallow Enter, SendInput will replay it right after replacement
        }
        return 0;
    }

    // Translate virtual key using the FOREGROUND window's keyboard layout (works seamlessly for RU & EN!)
    HKL hkl = GetKeyboardLayout(fgTid);
    BYTE kState[256] = {};
    GetKeyboardState(kState);
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) kState[VK_SHIFT] |= 0x80;
    if (GetKeyState(VK_CAPITAL) & 1) kState[VK_CAPITAL] |= 0x01;
    wchar_t uni[8] = {};
    // Flag 0x04 = do not modify keyboard dead-key state (Win10+)
    int rc = ToUnicodeEx(vk, kb->scanCode, kState, uni, 4, 0x04, hkl);
    if (rc != 1) return 0;
    wchar_t ch = uni[0];
    if (ch < 32) return 0;

    m_lastWasSpace = false;

    if (IsWordCharLocal(ch)) {
        // Auto-capitalize first letter after . / ! / ?
        if (m_capNext && m_wordLen == 0) {
            m_capNext = false;
            wchar_t up = UpperCharLocal(ch);
            if (up != ch) {
                wchar_t upStr[2] = { up, 0 };
                m_wordBuf[m_wordLen++] = up;
                m_wordBuf[m_wordLen] = 0;
                QueueEdit(0, upStr, false);
                return 1;
            }
        }
        if (m_wordLen < 36) {
            m_wordBuf[m_wordLen++] = ch;
            m_wordBuf[m_wordLen] = 0;
        }
        return 0;
    }

    // Explicit punctuation typed by user: auto-correct word right before punctuation!
    if (IsAnyPunct(ch)) {
        if (m_wordLen > 0) {
            wchar_t word[40] = {};
            memcpy(word, m_wordBuf, static_cast<size_t>(m_wordLen) * sizeof(wchar_t));
            word[m_wordLen] = 0;
            wchar_t fixed[48] = {};
            if (m_engine->AutoCorrect(word, fixed, 48)) {
                wchar_t repl[64] = {};
                swprintf_s(repl, L"%s%c", fixed, ch);
                QueueEdit(m_wordLen, repl, false);
                m_wordBuf[0] = 0;
                m_wordLen = 0;
                m_prevEndedWithPunct = true;
                if (IsEndPunct(ch)) {
                    m_sentBuf[0] = 0; m_sentLen = 0; m_wordsInSent = 0; m_capNext = true;
                }
                return 1;
            }
            m_engine->LearnWord(word);
            m_wordBuf[0] = 0;
            m_wordLen = 0;
        }
        m_prevEndedWithPunct = true;
        if (IsEndPunct(ch)) {
            m_sentBuf[0] = 0; m_sentLen = 0; m_wordsInSent = 0; m_capNext = true;
        } else if (m_sentLen < 250) {
            m_sentBuf[m_sentLen++] = ch;
            m_sentBuf[m_sentLen] = 0;
        }
        return 0;
    }

    // Any other symbol/digit resets current word
    m_wordBuf[0] = 0;
    m_wordLen = 0;
    return 0;
}

} // namespace ds
