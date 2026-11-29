#pragma once

#include <string>

namespace OpenWsaSettings::Backend
{
    bool IsProcessRunning(std::wstring const& exeName);
    bool IsWsaServiceRunning();
    std::wstring GetWsaClientAliasPath();

    // Launches the WSA host. args examples:
    //   /launch wsa://com.android.settings
    //   /shutdown
    bool RunWsaClient(std::wstring const& args, std::wstring* error = nullptr);
}
