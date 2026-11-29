#pragma once

#include "../Backend/IWsaBackend.h"
#include "../Backend/WsaAppsStore.h"

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <wincodec.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.ViewManagement.h>

namespace OpenWsaSettings::UI
{
    enum class WidgetMode : int32_t
    {
        FolderBox = 0,
        FloatingOrb = 1,
    };

    enum class WidgetBackdrop : int32_t
    {
        Acrylic = 0,
        LiquidGlass = 1,
        Mica = 2,
        PureTransparent = 3,
    };

    enum class WidgetIconSize : int32_t
    {
        Small = 0,  // 小（带名称）
        Medium = 1, // 中（默认，带名称）
        Large = 2,  // 大（无底部名称）
    };

    struct WidgetConfig
    {
        bool enabled{ false };
        WidgetMode mode{ WidgetMode::FolderBox };
        WidgetBackdrop backdrop{ WidgetBackdrop::Acrylic };
        int32_t blurLevel{ 65 };  // 0..100 user-adjustable Windows 11 Desktop Acrylic blur density
        int32_t cols{ 3 };
        int32_t rows{ 3 };
        WidgetIconSize iconSize{ WidgetIconSize::Medium };
        bool alwaysOnTop{ false };
        int32_t posX{ -99999 };   // Desktop icon grid column index (gridX), -99999 = auto
        int32_t posY{ -99999 };   // Desktop icon grid row index (gridY), -99999 = auto
        int32_t orbSide{ 0 };     // 0=Right, 1=Left
        int32_t orbY{ -1 };
    };

    // Route 2 Native Desktop Tile Engine:
    //  - Pure Win32 + Direct2D + DirectWrite + WIC + UpdateLayeredWindow (per-pixel alpha, ~5MB RAM, 0 WinUI crashes)
    //  - Physically embedded into Windows Desktop layer via SetParent(hwnd, SHELLDLL_DefView) above SysListView32
    //    -> 100% IMPOSSIBLE to float above any normal app window, 100% survives Win+D!
    //  - Strictly aligned to live Windows Desktop Icon Grid (LVM_GETITEMSPACING)
    //  - Automatically displaces overlapping Windows Desktop icons into nearest free grid slots on drop/resize!
    //  - Zero-sticky custom pointer state machine (verifies GetAsyncKeyState(VK_LBUTTON) every move)
    //  - Compact 26px flush system-accent header with open borderless glass cutout + mirrored draggable scrollbar
    //  - Real desktop wallpaper Gaussian blur for Acrylic / Liquid Glass / Mica
    //  - Native COM IDropTarget (APK drag-in) + Shell DoDragDrop (drag icon out to Desktop -> real .lnk shortcut!)
    class DesktopWidgetWindow : public std::enable_shared_from_this<DesktopWidgetWindow>
    {
    public:
        using ConfigChangedCallback = std::function<void(WidgetConfig const&)>;
        using RefreshAppsCallback = std::function<void()>;

        DesktopWidgetWindow(
            std::shared_ptr<OpenWsaSettings::Backend::IWsaBackend> backend,
            ConfigChangedCallback onConfigChanged,
            RefreshAppsCallback onRefreshApps);
        ~DesktopWidgetWindow();

        void ApplyConfig(WidgetConfig const& cfg);
        WidgetConfig GetConfig() const { return m_config; }
        static void QueryDesktopMaxGrid(int32_t& outMaxCols, int32_t& outMaxRows);

        void SetInstalledApps(std::vector<OpenWsaSettings::Backend::InstalledAppInfo> const& apps);
        void Show();
        void Hide();
        void Destroy();
        bool IsVisible() const noexcept { return m_visible; }
        HWND GetHwnd() const noexcept { return m_hwnd; }

        // Internal Win32 & COM drop callbacks
        LRESULT HandleWindowMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        void OnExternalDragOver(bool active);
        void OnExternalApkDrop(std::vector<std::wstring> const& apkPaths);

    private:
        struct DesktopGridMetrics
        {
            RECT workArea{};
            RECT desktopRect{};
            int cellW{ 75 };
            int cellH{ 103 };
            int originX{ 2 };
            int originY{ 2 };
            int maxCols{ 25 };
            int maxRows{ 10 };
            int desktopIconPx{ 48 };
            HWND defViewHwnd{ nullptr };
            HWND listViewHwnd{ nullptr };
            HWND hostHwnd{ nullptr };
        };

        struct TileMetrics
        {
            float iconPx{ 38.0f };
            float tileW{ 80.0f };
            float tileH{ 74.0f };
            float labelFont{ 11.0f };
            bool showLabel{ true };
        };

        enum class DragAction
        {
            None,
            MoveTile,
            ResizeLeft,
            ResizeRight,
            ResizeTop,
            ResizeBottom,
            DragScrollbar,
            DragTileItem,
            MoveOrb,
        };

        struct CachedIcon
        {
            winrt::com_ptr<IWICBitmap> fullBitmap;
            winrt::com_ptr<IWICBitmap> scaledBitmap;
            int scaledPx{ 0 };
            size_t iconHash{ 0 };
        };

        void EnsureWindowCreated();
        void EnsureGraphicsResources();
        void EnsureCompositionVisuals();
        void LoadWallpaperBlurCache();
        void UpdateAccentColorFromSystem();
        void UpdateParentAndLayer();
        void ApplyNativeDwmBackdrop();
        void PaintToDC(HDC targetDC);
        void SyncWindowGeometryForMode(bool displaceIcons);
        void SetOrbExpanded(bool expanded);
        void RenderLayered();

        DesktopGridMetrics QueryDesktopGridMetrics() const;
        void ComputeTileDesktopSlots(int32_t appCols, int32_t appRows, int& outSlotsW, int& outSlotsH) const;
        RECT ComputeDesktopTileRect(DesktopGridMetrics const& g, int gridX, int gridY, int slotsW, int slotsH) const;
        TileMetrics GetTileMetrics(float clientW, float clientH) const;
        double GetDpiScale() const;
        IWICBitmap* GetCrispScaledIcon(std::wstring const& pkg, int targetPx);

        void DisplaceOverlappingDesktopIcons(DesktopGridMetrics const& g, int gridX, int gridY, int slotsW, int slotsH);

        // Rendering helpers (Direct2D)
        void RenderBox(ID2D1RenderTarget* rt, float w, float h);
        void RenderOrb(ID2D1RenderTarget* rt, float w, float h);
        void DrawBlurredBackdrop(ID2D1RenderTarget* rt, float w, float h, float radius);
        void DrawHeaderAndBorder(ID2D1RenderTarget* rt, float w, float h, bool hasPending, float slideT);
        void DrawAppPane(ID2D1RenderTarget* rt, float paneX, float paneY, float paneW, float paneH, bool isPending);
        void DrawScrollbar(ID2D1RenderTarget* rt, float x, float y, float w, float h, float scrollY, float contentH, float viewH);

        // Input & hit-testing helpers
        void EndActiveDrag(bool commit);
        int HitTestEdge(POINT ptClient, int w, int h) const;
        int HitTestAppTile(POINT ptClient, bool& outIsPending) const;
        bool HitTestDot(POINT ptClient) const;
        bool HitTestHeader(POINT ptClient) const;
        bool HitTestScrollbar(POINT ptClient, float& outTrackTop, float& outTrackH) const;
        float GetMaxScroll(bool isPending) const;
        void ClampScrollOffsets();
        void StartSlideAnimation(bool showPending);
        void ShowContextMenuAt(POINT screenPt, int tileIndex, bool isPending);
        void StartExternalShortcutDrag(size_t installedIndex);

        void ApplySavedOrderToInstalledApps();
        void DecodeInstalledIconsCache();
        struct PendingInstallJob
        {
            std::wstring apkPath;
            std::wstring displayName;
            bool wakeVmIfNeeded{ false };
            bool removeFromPendingOnSuccess{ false };
        };

        void InstallPendingApkAt(size_t index);
        void RemovePendingApkAt(size_t index);
        void EnqueueApkInstall(std::wstring apkPath, std::wstring displayName, bool wakeVmIfNeeded, bool removeFromPendingOnSuccess);
        void PumpInstallQueue();
        void InstallApkInBackground(std::wstring apkPath, std::wstring displayName, bool wakeVmIfNeeded, bool removeFromPendingOnSuccess);
        void ShowStatusToast(std::wstring const& text, int durationMs = 2400);

        std::shared_ptr<OpenWsaSettings::Backend::IWsaBackend> m_backend;
        ConfigChangedCallback m_onConfigChanged;
        RefreshAppsCallback m_onRefreshApps;
        winrt::Microsoft::UI::Dispatching::DispatcherQueue m_dq{ nullptr };

        WidgetConfig m_config{};
        bool m_visible{ false };
        bool m_orbExpanded{ false };
        bool m_orbPrevMouseDown{ false };
        bool m_inContextMenu{ false };
        bool m_showingPending{ false };
        bool m_isInstalling{ false };
        bool m_dropHoverActive{ false };
        bool m_isEmbeddedInDesktop{ false };
        bool m_oleRegistered{ false };

        HWND m_hwnd{ nullptr };
        int m_winX{ 0 };
        int m_winY{ 0 };
        int m_winW{ 300 };
        int m_winH{ 309 };
        int m_lastDesktopCellW{ 0 };
        int m_lastDesktopCellH{ 0 };
        int m_lastDesktopIconPx{ 0 };

        winrt::Windows::UI::ViewManagement::UISettings m_uiSettings;
        winrt::event_token m_colorChangedToken{};
        D2D1_COLOR_F m_accentColor{ 0.96f, 0.51f, 0.40f, 1.0f };
        bool m_isDarkTheme{ true };

        // Graphics & DirectComposition GPU Pipeline (zero-flicker VSync + native Windows 11 DesktopAcrylicController)
        winrt::com_ptr<ID3D11Device> m_d3dDevice;
        winrt::com_ptr<ID2D1Factory1> m_d2dFactory;
        winrt::com_ptr<ID2D1Device> m_d2dDevice;
        winrt::com_ptr<IDWriteFactory> m_dwriteFactory;
        winrt::com_ptr<IWICImagingFactory> m_wicFactory;
        winrt::com_ptr<IDWriteTextFormat> m_tfHeader;
        winrt::com_ptr<IDWriteTextFormat> m_tfDot;
        winrt::com_ptr<IDWriteTextFormat> m_tfLabel;
        winrt::com_ptr<IDWriteTextFormat> m_tfToast;

        winrt::Microsoft::UI::Xaml::Window m_hostWindow{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Grid m_hostGrid{ nullptr };
        std::vector<HWND> m_bridgeChildHwnds;
        winrt::Microsoft::UI::Composition::Compositor m_compositor{ nullptr };
        winrt::Microsoft::UI::Composition::CompositionGraphicsDevice m_compGraphicsDevice{ nullptr };
        winrt::Microsoft::UI::Composition::CompositionDrawingSurface m_compSurface{ nullptr };
        winrt::Microsoft::UI::Composition::SpriteVisual m_contentVisual{ nullptr };
        winrt::Microsoft::UI::Composition::SystemBackdrops::DesktopAcrylicController m_acrylicController{ nullptr };
        winrt::Microsoft::UI::Composition::SystemBackdrops::SystemBackdropConfiguration m_backdropConfig{ nullptr };
        winrt::Windows::System::DispatcherQueueController m_osDqController{ nullptr };
        winrt::Windows::UI::Composition::Compositor m_osCompositor{ nullptr };
        winrt::Windows::UI::Composition::CompositionBrush m_transparentBackdropBrush{ nullptr };
        winrt::Windows::UI::Composition::CompositionEffectBrush m_blurEffectBrush{ nullptr };
        bool m_acrylicAttached{ false };
        bool m_usingCustomBlurBrush{ false };
        bool m_usingOrbTransparentMode{ false };
        int m_surfaceW{ 0 };
        int m_surfaceH{ 0 };
        bool m_layerInitialized{ false };
        bool m_layerWasOrb{ false };
        HWND m_layerOwner{ nullptr };

        std::wstring m_cachedWallpaperPath;
        uint64_t m_cachedWallpaperStamp{ 0 };
        int m_wallW{ 0 };
        int m_wallH{ 0 };
        std::vector<uint32_t> m_wallRaw;
        std::vector<uint32_t> m_wallBlurAcrylic;
        std::vector<uint32_t> m_wallBlurLiquid;
        std::vector<uint32_t> m_wallBlurMica;

        // Animation & scroll state
        float m_slideT{ 0.0f };       // 0.0 = Installed ("应用"), 1.0 = Uninstalled ("未安装")
        float m_slideTarget{ 0.0f };
        ULONGLONG m_slideStartTick{ 0 };
        float m_slideStartVal{ 0.0f };
        float m_installedScrollY{ 0.0f };
        float m_pendingScrollY{ 0.0f };
        int m_hoverTileIndex{ -1 };
        bool m_hoverIsPending{ false };
        bool m_hoverDot{ false };

        // Custom zero-sticky drag state machine
        DragAction m_dragAction{ DragAction::None };
        POINT m_dragStartScreen{};
        int m_dragStartGX{ 0 };
        int m_dragStartGY{ 0 };
        int m_dragStartSlotsW{ 4 };
        int m_dragStartSlotsH{ 3 };
        int m_dragStartWinX{ 0 };
        int m_dragStartWinY{ 0 };
        float m_dragStartScrollY{ 0.0f };
        int m_dragTileIdx{ -1 };
        bool m_dragTileIsPending{ false };
        bool m_dragMovedEnough{ false };
        bool m_pendingRightClick{ false };
        int m_curCursorShape{ -1 };

        // Smooth iOS/Launcher-style icon drag lift + spring-reflow animation state
        std::unordered_map<std::wstring, D2D1_POINT_2F> m_tileAnimOffset;
        bool m_dragTileLifted{ false };
        std::wstring m_dragTilePkg;
        float m_dragCursorX{ 0.0f };
        float m_dragCursorY{ 0.0f };
        float m_dragGrabOffsetX{ 0.0f };
        float m_dragGrabOffsetY{ 0.0f };
        float m_dragLiftScale{ 1.0f };
        std::wstring m_settlingPkg;
        float m_settlingScale{ 1.0f };
        ULONGLONG m_tileAnimLastTick{ 0 };
        ULONGLONG m_lastReorderTick{ 0 };

        // Toast state
        std::wstring m_toastText;
        ULONGLONG m_toastExpireTick{ 0 };

        // App & Icon data
        std::deque<PendingInstallJob> m_installQueue;
        std::vector<OpenWsaSettings::Backend::InstalledAppInfo> m_installedApps;
        std::vector<OpenWsaSettings::Backend::PendingApkEntry> m_pendingApks;
        std::unordered_map<std::wstring, CachedIcon> m_iconCache;

        // COM IDropTarget
        struct DropTargetImpl;
        DropTargetImpl* m_dropTarget{ nullptr };
    };
}
