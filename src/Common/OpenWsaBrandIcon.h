#pragma once

#include <Windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace openwsa::brand {

// Reads the live Windows system accent color (HKCU\Software\Microsoft\Windows\DWM\AccentColor,
// falling back to ColorizationColor / Windows 11 default #0078D4).
// Applies a gentle minimum-luminance guard only if the user picks a near-black accent so the
// emblem remains crisp against its #161719 charcoal frame.
COLORREF QueryWindowsAccentColor() noexcept;

// Ensures a caller-supplied RGB accent color is legible against the #161719 charcoal frame.
COLORREF NormalizeBrandAccent(uint8_t r, uint8_t g, uint8_t b) noexcept;

// Renders the official OpenWSA v8.6 unified-3D Bugdroid-OPEN + RoundedNeo WSA emblem
// into a fresh Win32 HICON (caller owns DestroyIcon).
HICON CreateBrandHIcon(int sizePx, COLORREF accentRgb) noexcept;

// Renders the square OpenWSA v8.6 brand icon as PNG bytes in memory (sizePx x sizePx).
bool RenderBrandPngBytes(int sizePx, COLORREF accentRgb, std::vector<uint8_t>& outPng) noexcept;

// Atomically writes a multi-resolution (16..256px) Vista+ PNG-in-ICO file.
bool WriteBrandIcoFile(const std::wstring& icoPath, COLORREF accentRgb) noexcept;

// Synchronizes on-disk brand icons (%LOCALAPPDATA%\OpenWsa\OpenWsaBrand.ico,
// <wsaRootDir>\OpenWsaSettings\Assets\AppIcon.ico, and <wsaRootDir>\Images\*.png)
// whenever accentRgb differs from the last written accent (or force == true).
// Safe to call from a background thread.
void SyncOnDiskBrandIcons(
    const std::wstring& wsaRootDir,
    COLORREF accentRgb,
    bool notifyShell = true,
    bool force = false) noexcept;

// Fires SyncOnDiskBrandIcons on a detached background thread so UI threads never block.
void SyncOnDiskBrandIconsAsync(
    const std::wstring& wsaRootDir,
    COLORREF accentRgb,
    bool notifyShell = true,
    bool force = false) noexcept;

// Helper to resolve the OpenWSA install root (directory containing OpenWsaSettings / Images / boot.vhdx)
// from the current module path.
std::wstring ResolveOpenWsaRootFromModule() noexcept;

} // namespace openwsa::brand
