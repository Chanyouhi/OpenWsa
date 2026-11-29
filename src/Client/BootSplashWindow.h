#pragma once

#include <Windows.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace openwsa::client {

enum class SplashBootChoice {
    None,
    StartAndroid,
    Bootloader,
    Recovery,
    PowerOff,
};

enum class SplashTickResult {
    Running,
    ReadyForAppReveal,
    FinishedNoApp,
    BootMenuBootloader,
    BootMenuRecovery,
    BootMenuPowerOff,
};

// Single-HWND cold-boot splash controller embedded directly inside DisplayHost's UI thread.
// Renders Acts 1-6f (4-color tiles, OKLCH frosted Bugdroid, OWSA finale, brand split exit)
// and Act 6g (zero-resize transparent DWM stage morph to the adopted Android app's exact rect),
// then detaches Direct2D so DisplayHost can dress the SAME HWND with a native Win11 titlebar
// and run the live D3D11 HLSL bottom-up diffusion reveal shader!
class ColdBootSplashSession {
public:
    ColdBootSplashSession();
    ~ColdBootSplashSession();

    ColdBootSplashSession(const ColdBootSplashSession&) = delete;
    ColdBootSplashSession& operator=(const ColdBootSplashSession&) = delete;

    // Creates/attaches Direct2D rendering onto the DisplayHost-owned single HWND.
    // When `resumeFromColorTiles` is true (user cancelled initial splash and re-launched while VM is still booting),
    // skips Acts 1-3 and starts directly at the 4 colored tiles + Bugdroid peek (guaranteeing >= 1 full peek!).
    bool Attach(HWND hwnd, bool resumeFromColorTiles = false) noexcept;
    // Fast UI-thread detach: unbinds only the HWND DirectComposition target (<0.5ms)
    // so full D3D11/D2D1/DComp COM teardown can run asynchronously on a worker thread.
    void DetachHwndOnly() noexcept;
    void Detach() noexcept;

    // Signals that an Android app task has adopted this HWND and rendered its first non-black frame.
    void SetAdoptedTarget(
        const RECT& targetVisualRect,
        const RECT& targetClientRect,
        const std::wstring& title) noexcept;

    // Signals bare cold boot completion (no app adopted, e.g. /restart) -> fade out cleanly.
    void NotifyBareSystemReady() noexcept;

    // Advances animation by dt seconds and renders 1 frame.
    // Returns ReadyForAppReveal on the exact frame Act6g lands (Direct2D render target already released!).
    SplashTickResult TickAndRender(float dt) noexcept;

    bool IsDarkTheme() const noexcept;
    bool IsMorphing() const noexcept;
    bool IsBootMenuActive() const noexcept;
    void OnSystemThemeChanged() noexcept;

    // Interactive 4-tile Boot Menu & blind hardware-style boot key combos (zero on-screen hint text).
    bool HitTestInteractive(int clientX, int clientY) const noexcept;
    bool HandleMouseMove(int clientX, int clientY) noexcept;
    bool HandleMouseClick(int clientX, int clientY) noexcept;
    bool HandleKeyDown(WPARAM vk) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// Standalone preview wrapper used by `OpenWsaClient.exe /preview-splash`.
class BootSplashWindow {
public:
    BootSplashWindow() = default;
    ~BootSplashWindow() = default;

    BootSplashWindow(const BootSplashWindow&) = delete;
    BootSplashWindow& operator=(const BootSplashWindow&) = delete;

    int RunModalPreview(uint32_t simulatedBootMs = 6800);
};

} // namespace openwsa::client
