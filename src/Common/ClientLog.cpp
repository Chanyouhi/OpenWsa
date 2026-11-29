#include "ClientLog.h"

#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <share.h>
#include <string>

namespace openwsa::client {

namespace {

std::mutex g_logMutex;
std::wstring g_logFileName = L"OpenWsaClient.log";
FILE* g_logFile = nullptr;

std::wstring GetTempDir() {
    wchar_t buf[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"TEMP", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return std::wstring(buf, n);
    }
    return L"C:\\Windows\\Temp";
}

} // namespace

void SetClientLogFileName(const wchar_t* fileName) noexcept {
    if (!fileName || !*fileName) {
        return;
    }
    std::lock_guard lock(g_logMutex);
    if (g_logFile) {
        fclose(g_logFile);
        g_logFile = nullptr;
    }
    g_logFileName = fileName;
}

void LogClientMessage(const wchar_t* format, ...) noexcept {
    if (!format) {
        return;
    }
    wchar_t body[1024]{};
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(body, _TRUNCATE, format, args);
    va_end(args);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t line[1280]{};
    _snwprintf_s(
        line,
        _TRUNCATE,
        L"[%04u-%02u-%02u %02u:%02u:%02u.%03u][pid=%lu][tid=%lu] %ls\r\n",
        st.wYear, st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long>(GetCurrentThreadId()),
        body);

    OutputDebugStringW(line);

    std::lock_guard lock(g_logMutex);
    if (!g_logFile) {
        const std::wstring logPath = (std::filesystem::path(GetTempDir()) / g_logFileName).wstring();
        g_logFile = _wfsopen(logPath.c_str(), L"ab", _SH_DENYNO);
        if (g_logFile) {
            setvbuf(g_logFile, nullptr, _IOFBF, 4096);
        }
    }
    if (g_logFile) {
        const int utf8Len = WideCharToMultiByte(CP_UTF8, 0, line, -1, nullptr, 0, nullptr, nullptr);
        if (utf8Len > 1) {
            std::string utf8(static_cast<size_t>(utf8Len - 1), '\0');
            WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8.data(), utf8Len - 1, nullptr, nullptr);
            fwrite(utf8.data(), 1, utf8.size(), g_logFile);
            fflush(g_logFile);
        }
    }
}

} // namespace openwsa::client
