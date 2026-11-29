#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace openwsa::i18n
{
    enum class Lang : int
    {
        ZhCN = 0,
        ZhTW = 1,
        EnUS = 2,
        JaJP = 3,
        KoKR = 4,
        DeDE = 5,
        FrFR = 6,
        EsES = 7,
        Count = 8
    };

    struct LanguageOption
    {
        const wchar_t* code;       // "auto", "zh-CN", "zh-TW", "en-US", "ja-JP", "ko-KR", "de-DE", "fr-FR", "es-ES"
        const wchar_t* nativeName; // Shown verbatim in picker (for "auto", passed through Tr())
        bool isAuto;
    };

    // Initializes active language from registry (HKCU\Software\Microsoft\WSA\UiLanguage)
    // and optional command-line override (--lang=<code>). Safe to call multiple times.
    void Initialize(const wchar_t* cmdLine = nullptr);

    // Reloads active language from registry (preserving CLI override if set).
    void Reload();

    // Active resolved language (never "auto").
    Lang GetActiveLang();
    const wchar_t* GetActiveLangCode();

    // Configured language code persisted in HKCU\Software\Microsoft\WSA\UiLanguage ("auto" or BCP-47 code).
    std::wstring GetConfiguredLangCode();
    bool SetConfiguredLangCode(const std::wstring& code);

    // Detects best matching supported language from Windows user UI language.
    Lang DetectSystemLang();

    // Returns all picker options (index 0 = "auto", indices 1..8 = 8 languages).
    const std::vector<LanguageOption>& GetLanguageOptions();

    // Primary translation lookup. Key is the canonical Simplified Chinese (zh-CN) string.
    // Returns zh-CN verbatim when active language is ZhCN; falls back to en-US then zh-CN if missing.
    const wchar_t* Tr(const wchar_t* zhCn);

    inline std::wstring TrS(const wchar_t* zhCn)
    {
        const wchar_t* s = Tr(zhCn);
        return s ? std::wstring(s) : std::wstring{};
    }

    // Verifies dictionary completeness for automated testing (--i18n-selftest).
    struct SelfTestResult
    {
        size_t totalKeys{ 0 };
        size_t missingTranslations{ 0 };
        std::wstring summary;
    };
    SelfTestResult RunSelfTest();
}
