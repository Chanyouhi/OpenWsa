#include "pch.h"
#include "WsaProcess.h"
#include "../Common/OpenWsaPackagePaths.h"

#include <tlhelp32.h>
#include <shlobj.h>
#include <sstream>

using namespace std::literals;

namespace OpenWsaSettings::Backend
{
    namespace
    {
        std::wstring LastErrorText(DWORD error)
        {
            wchar_t* buffer = nullptr;
            DWORD length = FormatMessageW(
                FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
            std::wstring text = length && buffer ? std::wstring(buffer, length) : L"";
            if (buffer)
            {
                LocalFree(buffer);
            }
            while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' || text.back() == L' '))
            {
                text.pop_back();
            }
            return text;
        }
    }

    bool IsProcessRunning(std::wstring const& exeName)
    {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        bool found = false;
        for (BOOL ok = Process32FirstW(snapshot, &entry); ok; ok = Process32NextW(snapshot, &entry))
        {
            if (_wcsicmp(entry.szExeFile, exeName.c_str()) == 0)
            {
                found = true;
                break;
            }
        }
        CloseHandle(snapshot);
        return found;
    }

    bool IsWsaServiceRunning()
    {
        SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
        if (!manager)
        {
            return false;
        }

        SC_HANDLE service = OpenServiceW(manager, L"WsaService", SERVICE_QUERY_STATUS);
        bool running = false;
        if (service)
        {
            SERVICE_STATUS_PROCESS status{};
            DWORD needed = 0;
            if (QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
                                     reinterpret_cast<LPBYTE>(&status), sizeof(status), &needed))
            {
                running = status.dwCurrentState == SERVICE_RUNNING ||
                          status.dwCurrentState == SERVICE_START_PENDING;
            }
            CloseServiceHandle(service);
        }
        CloseServiceHandle(manager);
        return running;
    }

    std::wstring GetWsaClientAliasPath()
    {
        wchar_t localAppData[MAX_PATH]{};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, localAppData)))
        {
            DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
            if (n == 0 || n >= MAX_PATH)
            {
                return L"";
            }
        }

        const std::wstring pfn = openwsa::common::ResolveActivePackageFamilyName();
        const std::wstring pfnAlias = std::wstring(localAppData) +
            L"\\Microsoft\\WindowsApps\\" + pfn + L"\\WsaClient.exe";
        if (GetFileAttributesW(pfnAlias.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            return pfnAlias;
        }
        const std::wstring globalAlias = std::wstring(localAppData) +
            L"\\Microsoft\\WindowsApps\\WsaClient.exe";
        if (GetFileAttributesW(globalAlias.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            return globalAlias;
        }
        return pfnAlias;
    }

    bool RunWsaClient(std::wstring const& args, std::wstring* error)
    {
        std::wstring alias = GetWsaClientAliasPath();
        if (alias.empty() || GetFileAttributesW(alias.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            if (error)
            {
                *error = L"WsaClient alias not found: " + alias;
            }
            return false;
        }

        std::wstring commandLine = L"\"" + alias + L"\" " + args;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        BOOL ok = CreateProcessW(
            nullptr,
            commandLine.data(),
            nullptr, nullptr, FALSE,
            CREATE_UNICODE_ENVIRONMENT,
            nullptr, nullptr,
            &startup, &process);
        if (!ok)
        {
            DWORD last = GetLastError();
            if (error)
            {
                *error = L"CreateProcess(WsaClient " + args + L") failed: " + std::to_wstring(last) + L" " + LastErrorText(last);
            }
            return false;
        }

        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return true;
    }
}
