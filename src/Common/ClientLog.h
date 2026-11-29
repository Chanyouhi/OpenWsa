#pragma once

namespace openwsa::client {

void SetClientLogFileName(const wchar_t* fileName) noexcept;
void LogClientMessage(const wchar_t* format, ...) noexcept;

} // namespace openwsa::client
