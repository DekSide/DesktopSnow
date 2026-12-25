#pragma once
#include "types.h"

namespace ds {

struct T9Suggestions {
    wchar_t items[4][40] = {};
    int count = 0;
    bool isLayoutFix[4] = {};
};

class T9Engine {
public:
    void LoadUserWords();
    void SaveUserWords() const;
    void LearnWord(const wchar_t* word);

    // Produces up to 4 live suggestions (prefix match, layout swap RU<->EN, common typo, fuzzy match)
    void Suggest(const wchar_t* word, T9Suggestions* out) const;

    // Returns true and writes replacement into outBuf if word should auto-correct on Space/Enter/punct
    bool AutoCorrect(const wchar_t* word, wchar_t* outBuf, int outCap) const;

    // Auto-punctuation helpers (shared between Notes editor and global system-wide T9!)
    static bool NeedsCommaBefore(const wchar_t* word);
    static bool NeedsCommaAfterIntro(const wchar_t* word, bool atSentenceStart);
    static bool IsQuestionSentence(const wchar_t* sentence);
    static wchar_t SentenceEndPunct(const wchar_t* sentence);

    // Utility: converts English QWERTY keystrokes to Russian ЙЦУКЕН or vice versa
    static bool ConvertLayoutEnToRu(const wchar_t* in, wchar_t* out, int cap);
    static bool ConvertLayoutRuToEn(const wchar_t* in, wchar_t* out, int cap);

    // Extracts the current active word right before the end of text
    static int ExtractLastWordStart(const wchar_t* text, int len);

    int UserWordCount() const { return m_userCount; }
    const wchar_t* UserWordAt(int idx) const { return (idx >= 0 && idx < m_userCount) ? m_userWords[idx] : L""; }
    bool AddUserWord(const wchar_t* word);
    bool RemoveUserWord(int idx);
    void ResetUserWords();

    int ShortcutCount() const { return m_scCount; }
    const wchar_t* ShortcutAliasAt(int idx) const { return (idx >= 0 && idx < m_scCount) ? m_scAlias[idx] : L""; }
    const wchar_t* ShortcutExpansionAt(int idx) const { return (idx >= 0 && idx < m_scCount) ? m_scExp[idx] : L""; }
    bool SetShortcut(const wchar_t* alias, const wchar_t* expansion);
    bool RemoveShortcut(int idx);

private:
    static constexpr int kMaxUserWords = 160;
    static constexpr int kMaxShortcuts = 32;
    wchar_t m_userWords[kMaxUserWords][32] = {};
    uint16_t m_userFreq[kMaxUserWords] = {};
    int m_userCount = 0;

    wchar_t m_scAlias[kMaxShortcuts][24] = {};
    wchar_t m_scExp[kMaxShortcuts][64] = {};
    int m_scCount = 0;
};

} // namespace ds
