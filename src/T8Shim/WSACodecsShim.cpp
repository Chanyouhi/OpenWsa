// T8 WSACodecs shim: forwards the two codec exports to WSACodecs_real.dll
// and rewrites the ADB 58526 bind to loopback.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string>
#include <cstring>

#pragma comment(lib, "ws2_32.lib")

using CreateDecoderFn = void* (__cdecl*)(void*);
using IsCodecSupportedFn = bool (__cdecl*)(int, bool);

static HMODULE g_real = nullptr;
static CreateDecoderFn g_createDecoder = nullptr;
static IsCodecSupportedFn g_isCodecSupported = nullptr;
static decltype(&bind) g_realBind = nullptr;
static INIT_ONCE g_realOnce = INIT_ONCE_STATIC_INIT;

static std::wstring SelfDirectory() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&SelfDirectory), &self)) {
        return L".";
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring result(path);
    const size_t slash = result.find_last_of(L'\\');
    return slash == std::wstring::npos ? L"." : result.substr(0, slash);
}

static void Log(const wchar_t* text) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    std::wstring path = std::wstring(temp) + L"wsa_t8_shim.log";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string utf8;
    if (size > 1) {
        utf8.resize(static_cast<size_t>(size - 1));
        WideCharToMultiByte(CP_UTF8, 0, text, -1, &utf8[0], size, nullptr, nullptr);
    }
    utf8 += "\r\n";
    DWORD written = 0;
    WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(file);
}

static BOOL CALLBACK LoadRealOnce(PINIT_ONCE, PVOID, PVOID*) {
    std::wstring path = SelfDirectory() + L"\\WSACodecs_real.dll";
    g_real = LoadLibraryW(path.c_str());
    if (!g_real) {
        Log(L"WSACodecs_real.dll load failed");
        return TRUE;
    }
    g_createDecoder = reinterpret_cast<CreateDecoderFn>(GetProcAddress(g_real,
        "?CreateAndroidMFTDecoder@@YAPEAVIMFTDecoderWrapper@@PEAUIMFDXGIDeviceManager@@@Z"));
    g_isCodecSupported = reinterpret_cast<IsCodecSupportedFn>(GetProcAddress(g_real,
        "?IsCodecSupported@@YA_NW4CodecType@@_N@Z"));
    if (!g_createDecoder || !g_isCodecSupported) {
        Log(L"WSACodecs_real.dll missing exports");
    }
    return TRUE;
}

static void EnsureReal() {
    InitOnceExecuteOnce(&g_realOnce, LoadRealOnce, nullptr, nullptr);
}

static bool PatchIat(HMODULE module, const char* functionName, void* replacement) {
    if (!module) {
        return false;
    }
    auto* base = reinterpret_cast<unsigned char*>(module);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
        return false;
    }
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) {
        return false;
    }
    auto* import = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; import->Name; ++import) {
        const char* dllName = reinterpret_cast<const char*>(base + import->Name);
        if (_stricmp(dllName, "ws2_32.dll") != 0) {
            continue;
        }
        auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->FirstThunk);
        auto* nameThunk = import->OriginalFirstThunk
            ? reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->OriginalFirstThunk)
            : thunk;
        for (; thunk->u1.Function; ++thunk, ++nameThunk) {
            if (IMAGE_SNAP_BY_ORDINAL(nameThunk->u1.Ordinal)) {
                continue;
            }
            auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(
                base + nameThunk->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(byName->Name), functionName) != 0) {
                continue;
            }
            DWORD oldProtect = 0;
            if (!VirtualProtect(&thunk->u1.Function, sizeof(void*),
                    PAGE_READWRITE, &oldProtect)) {
                return false;
            }
            thunk->u1.Function = reinterpret_cast<ULONG_PTR>(replacement);
            VirtualProtect(&thunk->u1.Function, sizeof(void*), oldProtect, &oldProtect);
            return true;
        }
    }
    return false;
}

static int WSAAPI HookBind(SOCKET s, const sockaddr* name, int namelen) {
    if (!g_realBind) {
        g_realBind = reinterpret_cast<decltype(&bind)>(
            GetProcAddress(GetModuleHandleW(L"ws2_32.dll"), "bind"));
        if (!g_realBind) {
            return SOCKET_ERROR;
        }
    }
    if (name && namelen >= static_cast<int>(sizeof(sockaddr_in6)) &&
        name->sa_family == AF_INET6) {
        auto* sin6 = reinterpret_cast<const sockaddr_in6*>(name);
        if (ntohs(sin6->sin6_port) == 58526 &&
            IN6_IS_ADDR_UNSPECIFIED(&sin6->sin6_addr)) {
            sockaddr_in6 copy = *sin6;
            static const unsigned char mapped[16] = {
                0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 127, 0, 0, 1
            };
            memcpy(&copy.sin6_addr, mapped, sizeof(mapped));
            Log(L"rewrote 58526 bind to ::ffff:127.0.0.1");
            return g_realBind(s, reinterpret_cast<const sockaddr*>(&copy), namelen);
        }
    }
    if (name && namelen >= static_cast<int>(sizeof(sockaddr_in)) &&
        name->sa_family == AF_INET) {
        auto* sin = reinterpret_cast<const sockaddr_in*>(name);
        if (ntohs(sin->sin_port) == 58526 && sin->sin_addr.s_addr == INADDR_ANY) {
            sockaddr_in copy = *sin;
            copy.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            Log(L"rewrote 58526 bind to 127.0.0.1");
            return g_realBind(s, reinterpret_cast<const sockaddr*>(&copy), namelen);
        }
    }
    return g_realBind(s, name, namelen);
}

static DWORD WINAPI PatchThread(LPVOID) {
    Log(L"T8 WSACodecs shim thread started");
    for (int i = 0; i < 1200; ++i) {
        HMODULE networking = GetModuleHandleW(L"Windows.Networking.dll");
        if (networking) {
            if (PatchIat(networking, "bind", reinterpret_cast<void*>(&HookBind))) {
                Log(L"patched Windows.Networking.dll bind IAT");
                return 0;
            }
        }
        Sleep(50);
    }
    Log(L"Windows.Networking.dll bind IAT not patched");
    return 1;
}

extern "C" void* __cdecl ProxyCreateAndroidMFTDecoder(void* deviceManager) {
    EnsureReal();
    return g_createDecoder ? g_createDecoder(deviceManager) : nullptr;
}

extern "C" bool __cdecl ProxyIsCodecSupported(int codecType, bool hardware) {
    EnsureReal();
    return g_isCodecSupported ? g_isCodecSupported(codecType, hardware) : false;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        CreateThread(nullptr, 0, PatchThread, nullptr, 0, nullptr);
    }
    return TRUE;
}
