#include "pch.h"
#include "../Common/OpenWsaI18n.h"
#ifdef max
#undef max
#endif
#ifdef min
#undef min
#endif
#include "Pages.h"
#include "UiTheme.h"
#include "../Backend/IWsaBackend.h"

#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>

#include <cstdio>
#include <sstream>

using namespace winrt;
using namespace winrt::Windows::Security::Cryptography;
using namespace winrt::Windows::Storage::Streams;
using namespace OpenWsaSettings::Backend;

namespace OpenWsaSettings::UI
{
    namespace
    {
        std::wstring FormatBytes(uint64_t bytes)
        {
            if (bytes == 0)
                return L"";
            wchar_t buf[64]{};
            constexpr double kKB = 1024.0;
            constexpr double kMB = 1024.0 * 1024.0;
            constexpr double kGB = 1024.0 * 1024.0 * 1024.0;
            if (bytes >= kGB)
                swprintf_s(buf, L"%.2f GB", bytes / kGB);
            else if (bytes >= 100.0 * kMB)
                swprintf_s(buf, L"%.0f MB", bytes / kMB);
            else if (bytes >= 10.0 * kMB)
                swprintf_s(buf, L"%.1f MB", bytes / kMB);
            else if (bytes >= kMB)
                swprintf_s(buf, L"%.2f MB", bytes / kMB);
            else if (bytes >= 100.0 * kKB)
                swprintf_s(buf, L"%.0f KB", bytes / kKB);
            else if (bytes >= 10.0 * kKB)
                swprintf_s(buf, L"%.1f KB", bytes / kKB);
            else
                swprintf_s(buf, L"%.2f KB", bytes / kKB);
            return buf;
        }

        std::wstring FormatPublisher(std::wstring const& pkg)
        {
            if (pkg.rfind(L"com.google.android.", 0) == 0)
                return L"android.google.com";
            if (pkg.rfind(L"com.android.", 0) == 0)
                return L"android.com";
            return pkg;
        }

        winrt::fire_and_forget DecodeIconAsync(Controls::Image img, std::wstring iconBase64)
        {
            try
            {
                IBuffer buffer = CryptographicBuffer::DecodeFromBase64String(hstring{ iconBase64 });
                InMemoryRandomAccessStream stream;
                co_await stream.WriteAsync(buffer);
                stream.Seek(0);

                Media::Imaging::BitmapImage bmp;
                bmp.DecodePixelWidth(36);
                bmp.DecodePixelHeight(36);
                co_await bmp.SetSourceAsync(stream);
                img.Source(bmp);
            }
            catch (...) {}
        }

        Xaml::UIElement MakeAppIconElement(std::wstring const& iconBase64)
        {
            if (!iconBase64.empty())
            {
                Controls::Image img;
                img.Width(36.0);
                img.Height(36.0);
                img.Stretch(Media::Stretch::Uniform);
                DecodeIconAsync(img, iconBase64);
                return img;
            }

            Controls::Border fallbackBox;
            fallbackBox.Width(36.0);
            fallbackBox.Height(36.0);
            fallbackBox.Child(MakeWsaIcon(L"\uE71D", 24.0));
            return fallbackBox;
        }

        Xaml::Style ChromePillStyle()
        {
            // Pure transparent interior + crisp visible pill stroke so the frosted Mica wallpaper glows cleanly through!
            static Xaml::Style s = LoadThemeStyle(
                L"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='Border'>"
                L"<Setter Property='Background' Value='Transparent'/>"
                L"<Setter Property='BorderBrush' Value='{ThemeResource ControlStrongStrokeColorDefaultBrush}'/>"
                L"<Setter Property='BorderThickness' Value='1.5'/>"
                L"<Setter Property='CornerRadius' Value='23'/>"
                L"</Style>");
            return s;
        }

        Xaml::Style ChromePopupStyle()
        {
            static Xaml::Style s = LoadThemeStyle(
                L"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='Border'>"
                L"<Setter Property='Background' Value='{ThemeResource ComboBoxDropDownBackground}'/>"
                L"<Setter Property='BorderBrush' Value='{ThemeResource ComboBoxDropDownBorderBrush}'/>"
                L"<Setter Property='BorderThickness' Value='1'/>"
                L"<Setter Property='CornerRadius' Value='14'/>"
                L"</Style>");
            return s;
        }
    }

    // Chrome New Tab "主页":
    //   3-Row (1* / Auto / 1*) Grid guarantees:
    //     - Row 0 (1*):   Sleek Century Gothic "OpenWsa" sitting cleanly above center
    //     - Row 1 (Auto): Transparent-stroked Search Pill at EXACT 50.0% vertical & horizontal center!
    //     - Row 2 (1*):   Dynamic Dockable Sub-Box ("小页面/框") hosting ANY pages torn off from the top tab bar
    //                     (default: "应用"), with draggable mini-tab pills + live drop-zone highlight + Floating Search Dropdown!
    Xaml::UIElement BuildHomePage(HomePageControls* outControls)
    {
        Controls::Grid homeGrid;
        homeGrid.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{ 0, 0, 0, 0 })); // catches outside clicks!
        Controls::RowDefinition r0, r1, r2;
        r0.Height(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        r1.Height(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        r2.Height(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        homeGrid.RowDefinitions().Append(r0);
        homeGrid.RowDefinitions().Append(r1);
        homeGrid.RowDefinitions().Append(r2);

        // Invisible focus-sink so clicking outside the Search Pill immediately blurs TextBox (stops blinking caret + clears accent border!)
        Controls::ContentControl focusSink;
        focusSink.Width(1.0);
        focusSink.Height(1.0);
        focusSink.Opacity(0.0);
        focusSink.IsHitTestVisible(false);
        focusSink.IsTabStop(true);
        focusSink.HorizontalAlignment(Xaml::HorizontalAlignment::Left);
        focusSink.VerticalAlignment(Xaml::VerticalAlignment::Top);
        homeGrid.Children().Append(focusSink);

        // Row 0 (bottom-aligned): Giant sleek "OpenWsa" wordmark in balanced Medium-SemiBold weight (560 — sweet spot between Regular 400 & Bold 700!)
        Controls::TextBlock brandTitle;
        brandTitle.Text(L"OpenWsa");
        brandTitle.FontFamily(Media::FontFamily(L"Segoe UI Variable Display, Century Gothic, Segoe UI"));
        brandTitle.FontSize(82.0);
        brandTitle.FontWeight(winrt::Windows::UI::Text::FontWeight{ 560 });
        brandTitle.CharacterSpacing(-12);
        brandTitle.HorizontalAlignment(Xaml::HorizontalAlignment::Center);
        brandTitle.VerticalAlignment(Xaml::VerticalAlignment::Bottom);
        brandTitle.Margin(Xaml::Thickness{ 0, 0, 0, 22.0 });
        Controls::Grid::SetRow(brandTitle, 0);
        homeGrid.Children().Append(brandTitle);

        // Row 1 (EXACT 50% vertical & horizontal center!): Transparent Stroked Chrome Search Pill
        Controls::Border pill;
        if (auto ps = ChromePillStyle())
            pill.Style(ps);
        else
        {
            pill.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{ 0, 0, 0, 0 }));
            pill.BorderThickness(Xaml::Thickness{ 1.5, 1.5, 1.5, 1.5 });
            pill.CornerRadius(Xaml::CornerRadius{ 24.0, 24.0, 24.0, 24.0 });
        }
        pill.Width(600.0);
        pill.Height(48.0);
        pill.CornerRadius(Xaml::CornerRadius{ 24.0, 24.0, 24.0, 24.0 });
        pill.Padding(Xaml::Thickness{ 18.0, 0, 10.0, 0 });
        pill.HorizontalAlignment(Xaml::HorizontalAlignment::Center);
        pill.VerticalAlignment(Xaml::VerticalAlignment::Center);

        Controls::Grid pillGrid;
        Controls::ColumnDefinition pc0, pc1;
        pc0.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        pc1.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        pillGrid.ColumnDefinitions().Append(pc0);
        pillGrid.ColumnDefinitions().Append(pc1);

        auto searchIcon = MakeSearchMagnifierIcon(16.0);
        if (auto fe = searchIcon.try_as<Xaml::FrameworkElement>())
        {
            fe.VerticalAlignment(Xaml::VerticalAlignment::Center);
            fe.Margin(Xaml::Thickness{ 2.0, 0, 8.0, 0 });
            Controls::Grid::SetColumn(fe, 0);
        }
        pillGrid.Children().Append(searchIcon);

        Controls::TextBox searchBox;
        searchBox.PlaceholderText(openwsa::i18n::Tr(L"搜索 OpenWsa 应用或设置功能..."));
        searchBox.FontSize(15.0);
        searchBox.BorderThickness(Xaml::Thickness{ 0, 0, 0, 0 });
        searchBox.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{ 0, 0, 0, 0 }));
        searchBox.Padding(Xaml::Thickness{ 2.0, 10.0, 6.0, 8.0 });
        searchBox.VerticalAlignment(Xaml::VerticalAlignment::Center);
        searchBox.VerticalContentAlignment(Xaml::VerticalAlignment::Center);
        try
        {
            auto clearBr = Media::SolidColorBrush(winrt::Windows::UI::Color{ 0, 0, 0, 0 });
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBackground"), clearBr);
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBackgroundPointerOver"), clearBr);
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBackgroundFocused"), clearBr);
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBackgroundDisabled"), clearBr);
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBorderBrush"), clearBr);
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBorderBrushPointerOver"), clearBr);
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBorderBrushFocused"), clearBr);
            searchBox.Resources().Insert(winrt::box_value(L"TextControlBorderBrushDisabled"), clearBr);
        }
        catch (...) {}

        // Tied directly to actual focus state:
        //  - While caret '|' is blinking (focused) -> accent border stays lit!
        //  - The instant you click anywhere outside -> focusSink takes focus -> caret STOPS blinking AND border resets!
        searchBox.GotFocus([pill](auto const&, auto const&)
        {
            try
            {
                winrt::Windows::UI::ViewManagement::UISettings us;
                auto ac = us.GetColorValue(winrt::Windows::UI::ViewManagement::UIColorType::AccentLight1);
                pill.BorderBrush(Media::SolidColorBrush(ac));
            }
            catch (...) {}
        });
        searchBox.LostFocus([pill](auto const&, auto const&)
        {
            try { pill.ClearValue(Controls::Border::BorderBrushProperty()); } catch (...) {}
        });

        SetAutomation(searchBox, openwsa::i18n::Tr(L"搜索应用或功能"), L"HomeGlobalSearchBox");
        Controls::Grid::SetColumn(searchBox, 1);
        pillGrid.Children().Append(searchBox);

        // NOTE: WinUI 3 TextBox already provides its own built-in native '×' clear button on the right;
        // do NOT add a second custom clear button outside it (prevents duplicate ×× icons!).
        pill.Child(pillGrid);
        pill.PointerPressed([](auto const&, Xaml::Input::PointerRoutedEventArgs const& args)
        {
            args.Handled(true);
        });
        Controls::Grid::SetRow(pill, 1);
        homeGrid.Children().Append(pill);

        // ------------------------------------------------------------------
        // Row 2 (1*): Chrome-Style Docked Sub-Box directly beneath the centered Search Pill
        //  - Uses the EXACT same Chrome tab strip geometry (concave fillets, neutral glass hover,
        //    horizontal drag-to-reorder, drag UP to restore to top bar) as the top Chrome tab bar!
        // ------------------------------------------------------------------
        Controls::Grid dockedSubBox;
        dockedSubBox.Margin(Xaml::Thickness{ kMediumMargin, 16.0, kMediumMargin, kMediumMargin });
        dockedSubBox.VerticalAlignment(Xaml::VerticalAlignment::Stretch);
        dockedSubBox.HorizontalAlignment(Xaml::HorizontalAlignment::Stretch);

        Controls::RowDefinition sbr0, sbr1;
        sbr0.Height(Xaml::GridLength{ 36.0, Xaml::GridUnitType::Pixel });
        sbr1.Height(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        dockedSubBox.RowDefinitions().Append(sbr0);
        dockedSubBox.RowDefinitions().Append(sbr1);

        // Mini Chrome tab strip sitting directly above and seamlessly joined to dockedContentSurface
        Controls::Canvas dockedTabCanvas;
        dockedTabCanvas.Height(36.0);
        dockedTabCanvas.HorizontalAlignment(Xaml::HorizontalAlignment::Stretch);
        dockedTabCanvas.VerticalAlignment(Xaml::VerticalAlignment::Top);
        Controls::Grid::SetRow(dockedTabCanvas, 0);

        Controls::Border dockedContentSurface;
        dockedContentSurface.CornerRadius(Xaml::CornerRadius{ 10.0, 10.0, 10.0, 10.0 });
        dockedContentSurface.BorderThickness(Xaml::Thickness{ 0.0, 0.0, 0.0, 0.0 });
        Controls::Grid dockedContentHost;
        dockedContentSurface.Child(dockedContentHost);
        Controls::Grid::SetRow(dockedContentSurface, 1);

        dockedSubBox.Children().Append(dockedContentSurface);
        dockedSubBox.Children().Append(dockedTabCanvas);
        Controls::Grid::SetRow(dockedSubBox, 2);
        homeGrid.Children().Append(dockedSubBox);

        // Clean neutral frosted-glass drop-zone highlight (ZERO text, ZERO blue border!)
        Controls::Border dockDropOverlay;
        dockDropOverlay.CornerRadius(Xaml::CornerRadius{ 10.0, 10.0, 10.0, 10.0 });
        dockDropOverlay.Margin(Xaml::Thickness{ kMediumMargin, 16.0, kMediumMargin, kMediumMargin });
        dockDropOverlay.BorderThickness(Xaml::Thickness{ 1.0, 1.0, 1.0, 1.0 });
        dockDropOverlay.IsHitTestVisible(false);
        dockDropOverlay.Visibility(Xaml::Visibility::Collapsed);
        Controls::Grid::SetRow(dockDropOverlay, 2);
        homeGrid.Children().Append(dockDropOverlay);

        // Floating Autocomplete Dropdown anchored directly beneath the centered Search Pill (overlays top of Row 2!)
        Controls::Border resultsPopup;
        if (auto pops = ChromePopupStyle())
            resultsPopup.Style(pops);
        resultsPopup.HorizontalAlignment(Xaml::HorizontalAlignment::Center);
        resultsPopup.VerticalAlignment(Xaml::VerticalAlignment::Top);
        resultsPopup.Width(600.0);
        resultsPopup.Margin(Xaml::Thickness{ 0, 8.0, 0, 16.0 });
        resultsPopup.Padding(Xaml::Thickness{ 6.0, 6.0, 6.0, 6.0 });
        resultsPopup.Visibility(Xaml::Visibility::Collapsed);

        Controls::ScrollViewer resultsSv;
        resultsSv.MaxHeight(240.0);
        resultsSv.VerticalScrollBarVisibility(Controls::ScrollBarVisibility::Auto);
        Controls::StackPanel resultsList;
        resultsList.Spacing(2.0);
        resultsSv.Content(resultsList);
        resultsPopup.Child(resultsSv);
        resultsPopup.PointerPressed([](auto const&, Xaml::Input::PointerRoutedEventArgs const& args)
        {
            args.Handled(true);
        });
        Controls::Grid::SetRow(resultsPopup, 2);
        homeGrid.Children().Append(resultsPopup);

        // Clicking anywhere outside the Search Pill immediately stops caret blinking, resets accent border & closes dropdown!
        homeGrid.PointerPressed([focusSink, resultsPopup](auto const&, auto const&)
        {
            try { focusSink.Focus(Xaml::FocusState::Programmatic); } catch (...) {}
            if (resultsPopup.Visibility() == Xaml::Visibility::Visible)
                resultsPopup.Visibility(Xaml::Visibility::Collapsed);
        });

        homeGrid.SizeChanged([pill, resultsPopup](auto const&, Xaml::SizeChangedEventArgs const& args)
        {
            const double availW = args.NewSize().Width - kMediumMargin * 2.0;
            if (availW > 180.0)
            {
                const double w = (std::min)(600.0, availW);
                pill.Width(w);
                resultsPopup.Width(w);
            }
        });

        if (outControls)
        {
            outControls->BrandTitleText = brandTitle;
            outControls->SearchBox = searchBox;
            outControls->SearchClearButton = nullptr;
            outControls->SearchResultsPopup = resultsPopup;
            outControls->SearchResultsList = resultsList;
            outControls->FocusSink = focusSink;
            outControls->DockedSubBox = dockedSubBox;
            outControls->DockedTabCanvas = dockedTabCanvas;
            outControls->DockedContentSurface = dockedContentSurface;
            outControls->DockedContentHost = dockedContentHost;
            outControls->DockDropOverlay = dockDropOverlay;
        }

        return homeGrid;
    }

    // Standalone reusable "应用" page — mounts seamlessly EITHER docked inside Home's Row 2 sub-box
    // OR popped up as a full Chrome tab in the top tab strip!
    Xaml::UIElement BuildAppsPage(AppsPageControls* outControls)
    {
        Controls::Grid pageRoot;
        Controls::RowDefinition pr0, pr1, pr2;
        pr0.Height(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        pr1.Height(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        pr2.Height(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        pageRoot.RowDefinitions().Append(pr0);
        pageRoot.RowDefinitions().Append(pr1);
        pageRoot.RowDefinitions().Append(pr2);

        // Page title header (shown when popped out as a full top tab; collapsed when docked inside Home sub-box)
        auto pageTitle = MakePageTitleHeader(openwsa::i18n::Tr(L"应用"));
        pageTitle.Margin(Xaml::Thickness{ kMediumMargin, 28.0, kMediumMargin, 4.0 });
        pageTitle.Visibility(Xaml::Visibility::Collapsed);
        Controls::Grid::SetRow(pageTitle, 0);
        pageRoot.Children().Append(pageTitle);

        // Toolbar row: "已找到 N 个应用" + inline ↻ Refresh Button
        Controls::Grid headerRow;
        Controls::ColumnDefinition ahc0, ahc1;
        ahc0.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        ahc1.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        headerRow.ColumnDefinitions().Append(ahc0);
        headerRow.ColumnDefinitions().Append(ahc1);
        headerRow.Padding(Xaml::Thickness{ 14.0, 6.0, 22.0, 6.0 });

        auto countTb = MakeSubtitleText(openwsa::i18n::Tr(L"已找到 0 个应用"));
        countTb.VerticalAlignment(Xaml::VerticalAlignment::Center);
        SetAutomation(countTb, openwsa::i18n::Tr(L"已找到 0 个应用"), L"InstalledAppsCountTextBlock");
        Controls::Grid::SetColumn(countTb, 0);
        headerRow.Children().Append(countTb);

        Controls::Button refreshBtn;
        ApplySubtleButtonStyle(refreshBtn);
        refreshBtn.MinWidth(30.0);
        refreshBtn.MinHeight(30.0);
        refreshBtn.CornerRadius(Xaml::CornerRadius{ 6.0, 6.0, 6.0, 6.0 });
        refreshBtn.Padding(Xaml::Thickness{ 6.0, 6.0, 6.0, 6.0 });
        auto refreshGlyph = MakeFluentIcon(L"\uE72C", 13.5);
        Media::RotateTransform spinTf;
        spinTf.CenterX(6.75);
        spinTf.CenterY(6.75);
        refreshGlyph.RenderTransform(spinTf);
        refreshBtn.Content(refreshGlyph);
        refreshBtn.Click([spinTf](auto const&, auto const&)
        {
            auto timer = Xaml::DispatcherTimer();
            timer.Interval(std::chrono::milliseconds(16));
            auto angle = std::make_shared<double>(0.0);
            timer.Tick([timer, spinTf, angle](auto const&, auto const&)
            {
                *angle += 24.0;
                if (*angle >= 360.0)
                {
                    spinTf.Angle(0.0);
                    timer.Stop();
                }
                else
                {
                    spinTf.Angle(*angle);
                }
            });
            timer.Start();
        });
        Controls::ToolTipService::SetToolTip(refreshBtn, winrt::box_value(openwsa::i18n::Tr(L"刷新已安装的应用")));
        SetAutomation(refreshBtn, openwsa::i18n::Tr(L"刷新已安装的应用"), L"RefreshAppsButton");
        Controls::Grid::SetColumn(refreshBtn, 1);
        headerRow.Children().Append(refreshBtn);

        Controls::Grid::SetRow(headerRow, 1);
        pageRoot.Children().Append(headerRow);

        // Internal ScrollViewer for the installed apps list (22px right gutter so vertical scrollbar NEVER overlaps app cards!)
        Controls::StackPanel listPanel;
        listPanel.Spacing(kCardGap);
        listPanel.Margin(Xaml::Thickness{ 12.0, 4.0, 22.0, 12.0 });

        Controls::ScrollViewer appsSv;
        appsSv.VerticalScrollBarVisibility(Controls::ScrollBarVisibility::Auto);
        appsSv.HorizontalScrollMode(Controls::ScrollMode::Disabled);
        appsSv.Content(listPanel);
        Controls::Grid::SetRow(appsSv, 2);
        pageRoot.Children().Append(appsSv);

        if (outControls)
        {
            outControls->HeaderGrid = headerRow;
            outControls->PageTitleText = pageTitle;
            outControls->PageScrollViewer = appsSv;
            outControls->CountText = countTb;
            outControls->RefreshButton = refreshBtn;
            outControls->ListPanel = listPanel;
            outControls->AppElementMap = std::make_shared<std::unordered_map<std::wstring, Xaml::FrameworkElement>>();
        }

        return pageRoot;
    }

    void PopulateAppsList(
        AppsPageControls const& controls,
        std::vector<InstalledAppInfo> const& apps,
        bool bridgeConnected,
        std::shared_ptr<IWsaBackend> const& backend)
    {
        if (!controls.ListPanel || !controls.CountText)
            return;

        controls.ListPanel.Children().Clear();
        if (controls.AppElementMap)
            controls.AppElementMap->clear();
        controls.CountText.Text(openwsa::i18n::Tr(L"已找到 ") + std::to_wstring(apps.size()) + openwsa::i18n::Tr(L" 个应用"));

        if (apps.empty())
        {
            if (!bridgeConnected)
            {
                Controls::StackPanel mid;
                mid.Spacing(2.0);
                mid.Children().Append(MakeTitleText(openwsa::i18n::Tr(L"OpenWsa 未运行")));
                mid.Children().Append(MakeSubtitleText(
                    openwsa::i18n::Tr(L"启动 OpenWsa 或打开任意 Android 应用后，点击右侧刷新按钮即可查看全部已安装应用。")));

                auto startBtn = MakeWsaButton(openwsa::i18n::Tr(L"启动 OpenWsa"), kSmallMargin, kSmallMargin);
                SetAutomation(startBtn, openwsa::i18n::Tr(L"启动 OpenWsa"), L"StartOpenWsaFromAppsButton");
                startBtn.Click([backend](auto const&, auto const&) -> winrt::fire_and_forget
                {
                    if (backend)
                    {
                        try { co_await backend->LaunchApp(L"com.android.settings"); } catch (...) {}
                    }
                });

                auto row = MakeSettingRow(L"\uE768", mid, startBtn, false,
                                          Xaml::Thickness{ 0, kSmallMargin, 0, kSmallMargin });
                controls.ListPanel.Children().Append(MakeCard(row));
            }
            return;
        }

        for (auto const& app : apps)
        {
            Controls::Grid rowGrid;
            Controls::ColumnDefinition c0, c1, c2, c3;
            c0.Width(Xaml::GridLength{ 36.0, Xaml::GridUnitType::Pixel });
            c1.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
            c2.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
            c3.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
            rowGrid.ColumnDefinitions().Append(c0);
            rowGrid.ColumnDefinitions().Append(c1);
            rowGrid.ColumnDefinitions().Append(c2);
            rowGrid.ColumnDefinitions().Append(c3);

            // Clickable launch button spanning icon + title + metadata so clicking the highlighted app opens it right away!
            Controls::Grid launchContent;
            Controls::ColumnDefinition lc0, lc1;
            lc0.Width(Xaml::GridLength{ 36.0, Xaml::GridUnitType::Pixel });
            lc1.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
            launchContent.ColumnDefinitions().Append(lc0);
            launchContent.ColumnDefinitions().Append(lc1);

            auto iconEl = MakeAppIconElement(app.iconBase64);
            if (auto fe = iconEl.try_as<Xaml::FrameworkElement>())
            {
                fe.VerticalAlignment(Xaml::VerticalAlignment::Center);
                Controls::Grid::SetColumn(fe, 0);
            }
            launchContent.Children().Append(iconEl);

            Controls::StackPanel mid;
            mid.Margin(Xaml::Thickness{ kSmallMargin, 0, 0, 0 });
            mid.VerticalAlignment(Xaml::VerticalAlignment::Center);
            mid.Children().Append(MakeTitleText(hstring{ app.label.empty() ? app.packageName : app.label }));

            Controls::StackPanel metaRow;
            metaRow.Orientation(Controls::Orientation::Horizontal);
            if (!app.version.empty())
            {
                metaRow.Children().Append(MakeSubtitleText(hstring{ app.version }));
                Controls::TextBlock sep = MakeSubtitleText(L"|");
                sep.Margin(Xaml::Thickness{ 8.0, 0, 8.0, 0 });
                metaRow.Children().Append(sep);
            }
            metaRow.Children().Append(MakeSubtitleText(hstring{ FormatPublisher(app.packageName) }));
            mid.Children().Append(metaRow);

            Controls::Grid::SetColumn(mid, 1);
            launchContent.Children().Append(mid);

            Controls::Button launchBtn;
            ApplySubtleButtonStyle(launchBtn);
            launchBtn.HorizontalAlignment(Xaml::HorizontalAlignment::Stretch);
            launchBtn.HorizontalContentAlignment(Xaml::HorizontalAlignment::Stretch);
            launchBtn.Padding(Xaml::Thickness{ 4.0, 4.0, 8.0, 4.0 });
            launchBtn.CornerRadius(Xaml::CornerRadius{ 6.0, 6.0, 6.0, 6.0 });
            launchBtn.Content(launchContent);
            std::wstring pkg = app.packageName;
            launchBtn.Click([backend, pkg](auto const&, auto const&)
            {
                if (backend) backend->LaunchApp(pkg);
            });
            Controls::Grid::SetColumn(launchBtn, 0);
            Controls::Grid::SetColumnSpan(launchBtn, 2);
            rowGrid.Children().Append(launchBtn);

            Controls::TextBlock sizeTb = MakeSubtitleText(hstring{ FormatBytes(app.sizeBytes) });
            sizeTb.VerticalAlignment(Xaml::VerticalAlignment::Center);
            sizeTb.Margin(Xaml::Thickness{ kSmallMargin, 0, kSmallMargin, 0 });
            Controls::Grid::SetColumn(sizeTb, 2);
            rowGrid.Children().Append(sizeTb);

            // Three-dots menu: 打开 / 应用设置 / 强制停止
            Controls::Button moreBtn;
            ApplySubtleButtonStyle(moreBtn);
            moreBtn.MinWidth(32.0);
            moreBtn.MinHeight(32.0);
            moreBtn.CornerRadius(Xaml::CornerRadius{ kControlCornerRadius, kControlCornerRadius, kControlCornerRadius, kControlCornerRadius });
            moreBtn.Padding(Xaml::Thickness{ 6.0, 6.0, 6.0, 6.0 });
            moreBtn.Content(MakeWsaIcon(L"\uE712", kMediumIconSize));
            SetAutomation(moreBtn, openwsa::i18n::Tr(L"应用选项菜单"));

            Controls::MenuFlyout flyout;

            Controls::MenuFlyoutItem openItem;
            openItem.Text(openwsa::i18n::Tr(L"打开"));
            openItem.Click([backend, pkg](auto const&, auto const&)
            {
                if (backend) backend->LaunchApp(pkg);
            });
            flyout.Items().Append(openItem);

            Controls::MenuFlyoutItem settingsItem;
            settingsItem.Text(openwsa::i18n::Tr(L"应用设置"));
            settingsItem.Click([backend, pkg](auto const&, auto const&)
            {
                if (backend) backend->OpenAppSettings(pkg);
            });
            flyout.Items().Append(settingsItem);

            flyout.Items().Append(Controls::MenuFlyoutSeparator());

            Controls::MenuFlyoutItem stopItem;
            stopItem.Text(openwsa::i18n::Tr(L"强制停止"));
            stopItem.IsEnabled(bridgeConnected);
            stopItem.Click([backend, pkg](auto const&, auto const&)
            {
                if (backend) backend->ForceStopApp(pkg);
            });
            flyout.Items().Append(stopItem);

            moreBtn.Flyout(flyout);
            Controls::Grid::SetColumn(moreBtn, 3);
            rowGrid.Children().Append(moreBtn);

            auto card = MakeCard(rowGrid);
            card.Padding(Xaml::Thickness{ 8.0, 4.0, kSmallMargin, 4.0 });
            card.CornerRadius(Xaml::CornerRadius{ 8.0, 8.0, 8.0, 8.0 });
            controls.ListPanel.Children().Append(card);

            if (controls.AppElementMap)
                controls.AppElementMap->insert_or_assign(pkg, card);
        }
    }
}
