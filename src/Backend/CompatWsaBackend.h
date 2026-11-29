#pragma once

#include "IWsaBackend.h"

namespace OpenWsaSettings::Backend
{
    std::unique_ptr<IWsaBackend> CreateCompatWsaBackend();
}
