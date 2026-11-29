#pragma once
#include "../Common/OpenWsaI18n.h"

#include <windows.h>
#pragma comment(lib, "gdi32.lib")

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Text.h>
#include <winrt/Windows.UI.ViewManagement.h>

namespace OpenWsaSettings::UI
{
    namespace Controls = winrt::Microsoft::UI::Xaml::Controls;
    namespace Media = winrt::Microsoft::UI::Xaml::Media;
    namespace Xaml = winrt::Microsoft::UI::Xaml;

    // Exact metrics decoded from original Thickness.xbf, TextBlock.xbf, Control.xbf, Theme.xbf
    inline constexpr double kSmallMargin = 12.0;          // Small*Margin
    inline constexpr double kSmallMediumMargin = 20.0;    // SmallMediumTopBottomMargin
    inline constexpr double kMediumMargin = 24.0;         // Medium*Margin
    inline constexpr double kLargeMargin = 40.0;          // Large*Margin
    inline constexpr double kCardGap = 6.0;               // Clean breathing room between rounded cards
    inline constexpr double kCardCornerRadius = 8.0;      // Unified 8px rounded corners for all cards & expanders
    inline constexpr double kControlCornerRadius = 6.0;   // Concentric 6px rounded corners for buttons/combos/inputs
    inline constexpr double kButtonMinWidth = 130.0;      // Control.xbf Button MinWidth="130"
    inline constexpr double kButtonMinHeight = 32.0;      // Control.xbf Button MinHeight="32"
    inline constexpr double kExpanderContentLeft = 68.0;  // ExpanderContentPadding = 68,0,0,0
    inline constexpr double kExpanderToggleRight = 61.0;  // ExpanderContentToggleRightMargin = 0,0,61,0
    inline constexpr double kExpanderContentRight = 73.0; // ExpanderContentRightMargin = 0,0,73,0
    inline constexpr double kPageTitleFontSize = 28.0;    // MainPage NavPageDisplayName FontSize="28"
    inline constexpr double kBaseFontSize = 14.0;         // BaseTextBlockStyle FontSize="14"
    inline constexpr double kSmallFontSize = 12.0;        // SmallTextBlockStyle FontSize="12"
    inline constexpr double kBaseIconSize = 20.0;         // Control.xbf FontIcon implicit FontSize="20"
    inline constexpr double kExternalLinkIconSize = 16.0; // Control.xbf ExternalLink FontSize="16"
    inline constexpr double kMediumIconSize = 16.0;       // NavView & inline info icons FontSize="16"

    inline std::wstring GetIconFontUri()
    {
        constexpr wchar_t const* kFallback = L", Segoe Fluent Icons, Segoe MDL2 Assets";
        try
        {
            auto pkgLoc = winrt::Windows::ApplicationModel::Package::Current().InstalledLocation().Path();
            std::filesystem::path root(pkgLoc.c_str());
            if (std::filesystem::exists(root / L"OpenWsaSettings" / L"Assets" / L"Fonts" / L"WSAIcons.ttf"))
                return std::wstring(L"ms-appx:///OpenWsaSettings/Assets/Fonts/WSAIcons.ttf#WSA Fluent Icons") + kFallback;
            if (std::filesystem::exists(root / L"Assets" / L"Fonts" / L"WSAIcons.ttf"))
                return std::wstring(L"ms-appx:///Assets/Fonts/WSAIcons.ttf#WSA Fluent Icons") + kFallback;
            if (std::filesystem::exists(root / L"Fonts" / L"WSAIcons" / L"WSAIcons.ttf"))
                return std::wstring(L"ms-appx:///Fonts/WSAIcons/WSAIcons.ttf#WSA Fluent Icons") + kFallback;
            return L"Segoe Fluent Icons, Segoe MDL2 Assets";
        }
        catch (...)
        {
            // Unpackaged WinUI 3: ms-appx:/// resolves relative to executable directory,
            // and wWinMain also registers Assets\Fonts\WSAIcons.ttf privately via AddFontResourceExW.
            wchar_t buf[MAX_PATH]{};
            GetModuleFileNameW(nullptr, buf, MAX_PATH);
            auto exeDir = std::filesystem::path(buf).parent_path();
            if (std::filesystem::exists(exeDir / L"Assets" / L"Fonts" / L"WSAIcons.ttf"))
                return std::wstring(L"ms-appx:///Assets/Fonts/WSAIcons.ttf#WSA Fluent Icons") + kFallback;
            if (std::filesystem::exists(exeDir / L"OpenWsaSettings" / L"Assets" / L"Fonts" / L"WSAIcons.ttf"))
                return std::wstring(L"ms-appx:///OpenWsaSettings/Assets/Fonts/WSAIcons.ttf#WSA Fluent Icons") + kFallback;
            return L"Segoe Fluent Icons, Segoe MDL2 Assets";
        }
    }

    inline void SetAutomation(Xaml::DependencyObject const& obj, wchar_t const* name, wchar_t const* automationId = nullptr)
    {
        if (!obj) return;
        if (name && *name)
            Xaml::Automation::AutomationProperties::SetName(obj, name);
        if (automationId && *automationId)
            Xaml::Automation::AutomationProperties::SetAutomationId(obj, automationId);
    }

    inline Media::FontFamily WsaIconFont()
    {
        // Use Windows 11 native Segoe Fluent Icons (with Segoe MDL2 Assets fallback) directly:
        // 100% of our 35 UI glyphs exist natively in Segoe Fluent Icons, avoiding any MSIX resources.pri
        // lookup failure across packaged and unpackaged launches.
        static Media::FontFamily font(L"Segoe Fluent Icons, Segoe MDL2 Assets");
        return font;
    }

    inline Media::FontFamily FluentIconFont()
    {
        static Media::FontFamily font(L"Segoe Fluent Icons, Segoe MDL2 Assets");
        return font;
    }

    inline Controls::FontIcon MakeFluentIcon(wchar_t const* glyph, double size = kBaseIconSize)
    {
        Controls::FontIcon icon;
        icon.FontFamily(FluentIconFont());
        icon.Glyph(glyph);
        icon.FontSize(size);
        icon.HorizontalAlignment(Xaml::HorizontalAlignment::Center);
        icon.VerticalAlignment(Xaml::VerticalAlignment::Center);
        return icon;
    }

    // Bespoke crisp vector icon (16x16 coordinate space) for Chrome Search magnifying glass & OpenWsa Home tab
    inline Xaml::UIElement MakeVectorIcon(wchar_t const* svgPathData, double size = 15.0, double strokeThickness = 1.5, bool filled = false)
    {
        std::wstring xaml =
            L"<Viewbox xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' Width='" +
            std::to_wstring(size) + L"' Height='" + std::to_wstring(size) +
            L"' Stretch='Uniform'><Canvas Width='20' Height='20'><Path Data='" +
            std::wstring(svgPathData) + L"' ";
        if (filled)
        {
            xaml += L"Fill='{ThemeResource TextFillColorPrimaryBrush}'/>";
        }
        else
        {
            xaml += L"Stroke='{ThemeResource TextFillColorPrimaryBrush}' StrokeThickness='" +
                    std::to_wstring(strokeThickness) +
                    L"' StrokeStartLineCap='Round' StrokeEndLineCap='Round' StrokeLineJoin='Round'/>";
        }
        xaml += L"</Canvas></Viewbox>";
        try
        {
            if (auto el = Xaml::Markup::XamlReader::Load(xaml).try_as<Xaml::UIElement>())
                return el;
        }
        catch (...) {}
        return MakeFluentIcon(L"\uE80F", size);
    }

    // Bespoke OpenWsa Home icon: full-bleed crisp rounded house vector with delicate 1.15px stroke matching Segoe Fluent Icons
    inline Xaml::UIElement MakeOpenWsaHomeIcon(double size = 17.5)
    {
        return MakeVectorIcon(
            L"M 2.0,9.6 L 10.0,2.2 L 18.0,9.6 M 4.2,8.0 L 4.2,17.2 C 4.2,17.8 4.6,18.2 5.2,18.2 L 14.8,18.2 C 15.4,18.2 15.8,17.8 15.8,17.2 L 15.8,8.0 M 8.1,18.2 L 8.1,12.6 C 8.1,12.1 8.5,11.7 9.0,11.7 L 11.0,11.7 C 11.5,11.7 11.9,12.1 11.9,12.6 L 11.9,18.2",
            size, 1.15, false);
    }

    // Bespoke OpenWsa Widget 2x2 rounded grid vector icon (matches Desktop Widget emblem & exact 15x15 box!)
    inline Xaml::UIElement MakeWidgetGridIcon(double size = 15.0)
    {
        return MakeVectorIcon(
            L"M 3,3 L 8.5,3 L 8.5,8.5 L 3,8.5 Z M 11.5,3 L 17,3 L 17,8.5 L 11.5,8.5 Z M 3,11.5 L 8.5,11.5 L 8.5,17 L 3,17 Z M 11.5,11.5 L 17,11.5 L 17,17 L 11.5,17 Z",
            size, 1.5, false);
    }

    // Bespoke Chrome-style crisp magnifying glass vector icon
    inline Xaml::UIElement MakeSearchMagnifierIcon(double size = 16.0)
    {
        return MakeVectorIcon(
            L"M 9.2,3.2 A 5.8,5.8 0 1 0 9.2,14.8 A 5.8,5.8 0 1 0 9.2,3.2 Z M 13.6,13.6 L 17.4,17.4",
            size, 1.75, false);
    }

    inline void ApplySubtleButtonStyle(Controls::Button const& btn)
    {
        if (!btn) return;
        try
        {
            auto res = Xaml::Application::Current().Resources();
            if (auto found = res.TryLookup(winrt::box_value(L"SubtleButtonStyle")))
            {
                if (auto style = found.try_as<Xaml::Style>())
                    btn.Style(style);
            }
        }
        catch (...) {}
    }

    inline Media::Brush TryThemeBrush(wchar_t const* resourceKey, winrt::Windows::UI::Color fallback)
    {
        try
        {
            auto res = Xaml::Application::Current().Resources();
            if (auto found = res.TryLookup(winrt::box_value(resourceKey)))
            {
                if (auto brush = found.try_as<Media::Brush>())
                    return brush;
            }
        }
        catch (...) {}
        return Media::SolidColorBrush(fallback);
    }

    inline Media::Brush CardBackgroundBrush()
    {
        return TryThemeBrush(L"CardBackgroundFillColorDefaultBrush", winrt::Windows::UI::Color{ 179, 255, 255, 255 });
    }

    inline Media::Brush CardBorderBrush()
    {
        return TryThemeBrush(L"CardStrokeColorDefaultBrush", winrt::Windows::UI::Color{ 25, 0, 0, 0 });
    }

    inline Media::Brush PrimaryTextBrush()
    {
        return TryThemeBrush(L"TextFillColorPrimaryBrush", winrt::Windows::UI::Color{ 228, 0, 0, 0 });
    }

    // Matches Theme.xbf SmallTextBrush (#FF5F5F5F in Light theme)
    inline Media::Brush SecondaryTextBrush()
    {
        return TryThemeBrush(L"TextFillColorSecondaryBrush", winrt::Windows::UI::Color{ 255, 95, 95, 95 });
    }

    inline Media::Brush DividerBrush()
    {
        return TryThemeBrush(L"DividerStrokeColorDefaultBrush", winrt::Windows::UI::Color{ 25, 0, 0, 0 });
    }

    inline Xaml::Style LoadThemeStyle(wchar_t const* xaml)
    {
        try
        {
            if (auto parsed = Xaml::Markup::XamlReader::Load(xaml))
                return parsed.try_as<Xaml::Style>();
        }
        catch (...) {}
        return nullptr;
    }

    inline Xaml::Style WsaCardStyle()
    {
        static Xaml::Style s = LoadThemeStyle(
            L"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='Border'>"
            L"<Setter Property='Background' Value='{ThemeResource CardBackgroundFillColorDefaultBrush}'/>"
            L"<Setter Property='BorderBrush' Value='{ThemeResource CardStrokeColorDefaultBrush}'/>"
            L"<Setter Property='BorderThickness' Value='1'/>"
            L"<Setter Property='CornerRadius' Value='8'/>"
            L"</Style>");
        return s;
    }

    inline Xaml::Style WsaDividerStyle()
    {
        static Xaml::Style s = LoadThemeStyle(
            L"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='Border'>"
            L"<Setter Property='Height' Value='1'/>"
            L"<Setter Property='BorderThickness' Value='0,1,0,0'/>"
            L"<Setter Property='BorderBrush' Value='{ThemeResource DividerStrokeColorDefaultBrush}'/>"
            L"</Style>");
        return s;
    }

    inline Xaml::Style WsaPrimaryTextStyle()
    {
        static Xaml::Style s = LoadThemeStyle(
            L"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='TextBlock'>"
            L"<Setter Property='Foreground' Value='{ThemeResource TextFillColorPrimaryBrush}'/>"
            L"</Style>");
        return s;
    }

    inline Xaml::Style WsaSecondaryTextStyle()
    {
        static Xaml::Style s = LoadThemeStyle(
            L"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='TextBlock'>"
            L"<Setter Property='Foreground' Value='{ThemeResource TextFillColorSecondaryBrush}'/>"
            L"</Style>");
        return s;
    }

    inline Xaml::Style WsaSecondaryIconStyle()
    {
        static Xaml::Style s = LoadThemeStyle(
            L"<Style xmlns='http://schemas.microsoft.com/winfx/2006/xaml/presentation' TargetType='FontIcon'>"
            L"<Setter Property='Foreground' Value='{ThemeResource TextFillColorSecondaryBrush}'/>"
            L"</Style>");
        return s;
    }

    inline Controls::FontIcon MakeWsaIcon(wchar_t const* glyph, double size = kBaseIconSize)
    {
        Controls::FontIcon icon;
        icon.FontFamily(WsaIconFont());
        icon.Glyph(glyph);
        icon.FontSize(size);
        icon.HorizontalAlignment(Xaml::HorizontalAlignment::Center);
        icon.VerticalAlignment(Xaml::VerticalAlignment::Center);
        return icon;
    }

    inline Controls::FontIcon MakeExternalLinkIcon()
    {
        auto icon = MakeWsaIcon(L"\uE8A7", kExternalLinkIconSize);
        if (auto style = WsaSecondaryIconStyle())
            icon.Style(style);
        else
            icon.Foreground(SecondaryTextBrush());
        return icon;
    }

    // Icon-only ExternalLink HyperlinkButton matching FilesLink / PrivacySettingsLink / PreviewProgramLink / DiagnosticDataViewerLink
    inline Controls::HyperlinkButton MakeExternalLinkButton(winrt::hstring const& uriText, double rightMargin = kSmallMargin)
    {
        Controls::HyperlinkButton btn;
        btn.Content(MakeExternalLinkIcon());
        btn.CornerRadius(Xaml::CornerRadius{ kControlCornerRadius, kControlCornerRadius, kControlCornerRadius, kControlCornerRadius });
        btn.Padding(Xaml::Thickness{ 6.0, 6.0, 6.0, 6.0 });
        btn.Margin(Xaml::Thickness{ 0, 0, rightMargin, 0 });
        btn.VerticalAlignment(Xaml::VerticalAlignment::Center);
        if (!uriText.empty())
        {
            btn.Click([uriText](auto const&, auto const&)
            {
                try { winrt::Windows::System::Launcher::LaunchUriAsync(winrt::Windows::Foundation::Uri(uriText)); }
                catch (...) {}
            });
        }
        return btn;
    }

    // BaseTextBlockStyle: Segoe UI, FontSize=14, Wrap, CharacterEllipsis
    inline Controls::TextBlock MakeTitleText(winrt::hstring const& text)
    {
        Controls::TextBlock tb;
        tb.Text(text);
        if (auto style = WsaPrimaryTextStyle())
            tb.Style(style);
        else
            tb.Foreground(PrimaryTextBrush());
        tb.FontSize(kBaseFontSize);
        tb.TextWrapping(Xaml::TextWrapping::Wrap);
        tb.TextTrimming(Xaml::TextTrimming::CharacterEllipsis);
        return tb;
    }

    // SmallTextBlockStyle: Segoe UI, FontSize=12, SmallTextBrush, Wrap, CharacterEllipsis
    inline Controls::TextBlock MakeSubtitleText(winrt::hstring const& text)
    {
        Controls::TextBlock tb;
        tb.Text(text);
        if (auto style = WsaSecondaryTextStyle())
            tb.Style(style);
        else
            tb.Foreground(SecondaryTextBrush());
        tb.FontSize(kSmallFontSize);
        tb.TextWrapping(Xaml::TextWrapping::Wrap);
        tb.TextTrimming(Xaml::TextTrimming::CharacterEllipsis);
        return tb;
    }

    // Matches Control.xbf Button implicit style (MinWidth=130, MinHeight=32, CornerRadius=4, Margin=12,0,12,0)
    inline Controls::Button MakeWsaButton(
        winrt::hstring const& text,
        double leftMargin = kSmallMargin,
        double rightMargin = kSmallMargin)
    {
        Controls::Button btn;
        btn.MinWidth(kButtonMinWidth);
        btn.MinHeight(kButtonMinHeight);
        btn.CornerRadius(Xaml::CornerRadius{ kControlCornerRadius, kControlCornerRadius, kControlCornerRadius, kControlCornerRadius });
        btn.Margin(Xaml::Thickness{ leftMargin, 0, rightMargin, 0 });
        btn.VerticalAlignment(Xaml::VerticalAlignment::Center);

        Controls::TextBlock tb;
        tb.Text(text);
        tb.FontSize(kBaseFontSize);
        tb.Padding(Xaml::Thickness{ 5.0, 0, 5.0, 0 });
        btn.Content(tb);
        return btn;
    }

    // Matches Control.xbf & ToggleSwitch.xbf RightAlignedCompactToggleSwitchStyle:
    // label ("开"/"关") sits to the LEFT of the switch thumb, thumb right-aligned!
    inline Controls::StackPanel MakeLeftLabelToggle(
        Controls::ToggleSwitch& outToggle,
        bool isOn,
        bool enabled = true,
        double rightMargin = kSmallMargin)
    {
        Controls::StackPanel container;
        container.Orientation(Controls::Orientation::Horizontal);
        container.Spacing(6.0);
        container.VerticalAlignment(Xaml::VerticalAlignment::Center);
        container.HorizontalAlignment(Xaml::HorizontalAlignment::Right);
        container.Margin(Xaml::Thickness{ kSmallMargin, 0, rightMargin, 0 });

        Controls::TextBlock stateLabel;
        stateLabel.Text(isOn ? openwsa::i18n::Tr(L"开") : openwsa::i18n::Tr(L"关"));
        if (auto style = WsaPrimaryTextStyle())
            stateLabel.Style(style);
        else
            stateLabel.Foreground(PrimaryTextBrush());
        stateLabel.FontSize(kBaseFontSize);
        stateLabel.VerticalAlignment(Xaml::VerticalAlignment::Center);

        Controls::ToggleSwitch ts;
        ts.OnContent(winrt::box_value(L""));
        ts.OffContent(winrt::box_value(L""));
        ts.IsOn(isOn);
        ts.IsEnabled(enabled);
        ts.MinWidth(0);
        ts.Width(44.0);
        ts.Padding(Xaml::Thickness{ 0, 0, 0, 0 });
        ts.VerticalAlignment(Xaml::VerticalAlignment::Center);

        ts.Toggled([stateLabel](auto const& sender, auto const&)
        {
            if (auto s = sender.try_as<Controls::ToggleSwitch>())
                stateLabel.Text(s.IsOn() ? openwsa::i18n::Tr(L"开") : openwsa::i18n::Tr(L"关"));
        });

        container.Children().Append(stateLabel);
        container.Children().Append(ts);
        outToggle = ts;
        return container;
    }

    inline Controls::StackPanel MakeSimpleToggle(bool isOn, bool enabled = true, double rightMargin = kSmallMargin)
    {
        Controls::ToggleSwitch dummy{ nullptr };
        return MakeLeftLabelToggle(dummy, isOn, enabled, rightMargin);
    }

    // Dividers inside Expander body: Margin="-70,0,0,0" spans to left edge of Expander card
    inline Controls::Border MakeDivider(double leftMargin = -70.0)
    {
        Controls::Border div;
        if (auto style = WsaDividerStyle())
        {
            div.Style(style);
        }
        else
        {
            div.Height(1.0);
            div.BorderThickness(Xaml::Thickness{ 0, 1.0, 0, 0 });
            div.BorderBrush(DividerBrush());
        }
        div.Margin(Xaml::Thickness{ leftMargin, 0, 0, 0 });
        return div;
    }

    // Matches Control.xbf GridBorderStyle: CornerRadius="3", BorderThickness="1,1,1,1"
    inline Controls::Border MakeCard(Xaml::UIElement const& content)
    {
        Controls::Border card;
        if (auto style = WsaCardStyle())
        {
            card.Style(style);
        }
        else
        {
            card.Background(CardBackgroundBrush());
            card.BorderBrush(CardBorderBrush());
            card.BorderThickness(Xaml::Thickness{ 1.0, 1.0, 1.0, 1.0 });
            card.CornerRadius(Xaml::CornerRadius{ kCardCornerRadius, kCardCornerRadius, kCardCornerRadius, kCardCornerRadius });
        }
        card.Child(content);
        return card;
    }

    // Matches HyperlinkButton inside WrapPanel: Padding="0", FontSize=12
    inline Controls::HyperlinkButton MakeCompactLink(winrt::hstring const& text, winrt::hstring const& uriText)
    {
        Controls::HyperlinkButton link;
        Controls::TextBlock tb;
        tb.Text(text);
        tb.FontSize(kSmallFontSize);
        link.Content(tb);
        link.MinHeight(12.0);
        link.Padding(Xaml::Thickness{ 0, 0, 0, 0 });
        if (!uriText.empty())
        {
            link.Click([uriText](auto const&, auto const&)
            {
                try { winrt::Windows::System::Launcher::LaunchUriAsync(winrt::Windows::Foundation::Uri(uriText)); }
                catch (...) {}
            });
        }
        return link;
    }

    // Standard 3-column setting row matching SystemPage.xbf / AdvancedPage.xbf / AboutPage.xbf:
    // Col0 = Auto (FontIcon 20px, Margin="24,0,24,0"), Col1 = *, Col2 = Auto
    inline Controls::Grid MakeSettingRow(
        wchar_t const* glyph,
        Xaml::UIElement const& middleContent,
        Xaml::UIElement const& rightControl,
        bool spacerIcon = false,
        Xaml::Thickness margin = Xaml::Thickness{ 0, kSmallMargin, 0, kSmallMargin })
    {
        Controls::Grid grid;
        grid.Margin(margin);

        Controls::ColumnDefinition c0, c1, c2;
        c0.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        c1.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        c2.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        grid.ColumnDefinitions().Append(c0);
        grid.ColumnDefinitions().Append(c1);
        grid.ColumnDefinitions().Append(c2);

        if (glyph != nullptr)
        {
            auto icon = MakeWsaIcon(glyph, kBaseIconSize);
            icon.Margin(Xaml::Thickness{ kMediumMargin, 0, kMediumMargin, 0 });
            if (spacerIcon) icon.Opacity(0.0);
            Controls::Grid::SetColumn(icon, 0);
            grid.Children().Append(icon);
        }

        if (middleContent)
        {
            if (auto fe = middleContent.try_as<Xaml::FrameworkElement>())
            {
                fe.VerticalAlignment(Xaml::VerticalAlignment::Center);
                Controls::Grid::SetColumn(fe, 1);
            }
            grid.Children().Append(middleContent);
        }

        if (rightControl)
        {
            if (auto fe = rightControl.try_as<Xaml::FrameworkElement>())
            {
                fe.VerticalAlignment(Xaml::VerticalAlignment::Center);
                Controls::Grid::SetColumn(fe, 2);
            }
            grid.Children().Append(rightControl);
        }

        return grid;
    }

    // Expander matching original WsaExpander + ExpanderStyle:
    // Header icon uses ExpanderIconMargin (8,0,24,0), Content uses ExpanderContentPadding (68,0,0,0)
    inline Controls::Expander MakeWsaExpander(
        wchar_t const* glyph,
        winrt::hstring const& title,
        Xaml::UIElement const& bodyContent,
        bool isExpanded = false,
        winrt::hstring const& rightSummary = L"",
        Controls::TextBlock* outRightSummary = nullptr)
    {
        Controls::Expander exp;
        exp.HorizontalAlignment(Xaml::HorizontalAlignment::Stretch);
        exp.HorizontalContentAlignment(Xaml::HorizontalAlignment::Stretch);
        exp.IsExpanded(isExpanded);
        exp.CornerRadius(Xaml::CornerRadius{ kCardCornerRadius, kCardCornerRadius, kCardCornerRadius, kCardCornerRadius });
        exp.Margin(Xaml::Thickness{ 0, 0, 0, 0 });
        exp.Padding(Xaml::Thickness{ kExpanderContentLeft, 0, 0, 0 });

        // Original Expander header has NO explicit margin; ExpanderStyle supplies the
        // 12px header padding (48px total card height at 20px text).
        Controls::Grid header;
        Controls::ColumnDefinition hc0, hc1, hc2;
        hc0.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        hc1.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Star });
        hc2.Width(Xaml::GridLength{ 1.0, Xaml::GridUnitType::Auto });
        header.ColumnDefinitions().Append(hc0);
        header.ColumnDefinitions().Append(hc1);
        header.ColumnDefinitions().Append(hc2);

        auto icon = MakeWsaIcon(glyph, kBaseIconSize);
        icon.Margin(Xaml::Thickness{ 8.0, 0, kMediumMargin, 0 });
        Controls::Grid::SetColumn(icon, 0);
        header.Children().Append(icon);

        auto titleTb = MakeTitleText(title);
        titleTb.VerticalAlignment(Xaml::VerticalAlignment::Center);
        Controls::Grid::SetColumn(titleTb, 1);
        header.Children().Append(titleTb);

        if (!rightSummary.empty() || outRightSummary != nullptr)
        {
            auto summaryTb = MakeSubtitleText(rightSummary);
            summaryTb.FontSize(kBaseFontSize);
            summaryTb.VerticalAlignment(Xaml::VerticalAlignment::Center);
            Controls::Grid::SetColumn(summaryTb, 2);
            header.Children().Append(summaryTb);
            if (outRightSummary) *outRightSummary = summaryTb;
        }

        exp.Header(header);
        exp.Content(bodyContent);
        return exp;
    }

    struct SearchEntry
    {
        std::wstring tabId;      // L"home", L"widget", L"system", L"advanced", L"about"
        std::wstring tabTitle;   // L"主页", L"组件", L"系统", L"高级设置", L"关于"
        std::wstring title;
        std::wstring subtitle;
        std::wstring keywords;
        std::wstring glyph;
        Controls::Expander parentExpander{ nullptr };
        Xaml::FrameworkElement targetElement{ nullptr };
    };

    inline std::wstring ToLowerCopy(std::wstring s)
    {
        for (auto& ch : s)
            ch = static_cast<wchar_t>(std::towlower(ch));
        return s;
    }

    inline Controls::TextBlock MakePageTitleHeader(winrt::hstring const& title)
    {
        Controls::TextBlock tb;
        tb.Text(title);
        if (auto style = WsaPrimaryTextStyle())
            tb.Style(style);
        else
            tb.Foreground(PrimaryTextBrush());
        tb.FontSize(kPageTitleFontSize);
        tb.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
        // Generous top headroom (28px + 12px ScrollViewer margin = 40px) so the 26px downward-expanding tab flap never overlaps page headings!
        tb.Margin(Xaml::Thickness{ 0, 28.0, 0, kSmallMargin });
        return tb;
    }

    // Smooth accent-tinted highlight flash ("亮一下") after scrolling to a searched app or setting!
    inline void FlashHighlightElement(Xaml::FrameworkElement const& el)
    {
        if (!el) return;
        winrt::Windows::UI::Color accent{ 255, 0, 120, 212 };
        try
        {
            winrt::Windows::UI::ViewManagement::UISettings us;
            accent = us.GetColorValue(winrt::Windows::UI::ViewManagement::UIColorType::AccentLight1);
        }
        catch (...) {}

        auto timer = Xaml::DispatcherTimer();
        timer.Interval(std::chrono::milliseconds(28));
        auto step = std::make_shared<int>(0);
        constexpr int kTotalSteps = 48; // ~1.35s smooth pulse

        auto border = el.try_as<Controls::Border>();
        auto panel = el.try_as<Controls::Panel>();
        auto expander = el.try_as<Controls::Expander>();
        auto ctrl = (!expander) ? el.try_as<Controls::Control>() : Controls::Control{ nullptr };

        // Preserve non-styled custom border thickness/brush if needed
        Media::Brush origBg{ nullptr };
        Media::Brush origBorderBrush{ nullptr };
        Xaml::Thickness origBorderThick{ 1, 1, 1, 1 };
        bool borderHadStyle = false;
        if (border)
        {
            borderHadStyle = (border.Style() != nullptr);
            origBg = border.Background();
            origBorderBrush = border.BorderBrush();
            origBorderThick = border.BorderThickness();
        }

        timer.Tick([timer, step, accent, border, panel, expander, ctrl, borderHadStyle, origBg, origBorderBrush, origBorderThick](auto const&, auto const&)
        {
            int s = ++(*step);
            if (s > kTotalSteps)
            {
                timer.Stop();
                try
                {
                    if (border)
                    {
                        if (borderHadStyle)
                        {
                            border.ClearValue(Controls::Border::BackgroundProperty());
                            border.ClearValue(Controls::Border::BorderBrushProperty());
                            border.ClearValue(Controls::Border::BorderThicknessProperty());
                        }
                        else
                        {
                            border.Background(origBg);
                            border.BorderBrush(origBorderBrush);
                            border.BorderThickness(origBorderThick);
                        }
                    }
                    else if (panel)
                    {
                        panel.ClearValue(Controls::Panel::BackgroundProperty());
                    }
                    else if (expander)
                    {
                        expander.ClearValue(Controls::Control::BorderBrushProperty());
                        expander.ClearValue(Controls::Control::BackgroundProperty());
                    }
                    else if (ctrl)
                    {
                        ctrl.ClearValue(Controls::Control::BackgroundProperty());
                    }
                }
                catch (...) {}
                return;
            }

            // Fast rise (0..6), gentle hold (6..16), smooth ease-out fade (16..48)
            float intensity = 0.0f;
            if (s <= 6)
                intensity = static_cast<float>(s) / 6.0f;
            else if (s <= 16)
                intensity = 1.0f;
            else
            {
                float u = static_cast<float>(s - 16) / static_cast<float>(kTotalSteps - 16);
                intensity = (1.0f - u) * (1.0f - u);
            }

            uint8_t bgA = static_cast<uint8_t>(std::clamp(std::lround(intensity * 68.0f), 0l, 255l));
            uint8_t brA = static_cast<uint8_t>(std::clamp(std::lround(intensity * 235.0f), 0l, 255l));
            try
            {
                if (border)
                {
                    border.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{ bgA, accent.R, accent.G, accent.B }));
                    border.BorderBrush(Media::SolidColorBrush(winrt::Windows::UI::Color{ brA, accent.R, accent.G, accent.B }));
                    border.BorderThickness(Xaml::Thickness{ 1.5, 1.5, 1.5, 1.5 });
                }
                else if (panel)
                {
                    panel.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{ bgA, accent.R, accent.G, accent.B }));
                }
                else if (expander)
                {
                    expander.BorderBrush(Media::SolidColorBrush(winrt::Windows::UI::Color{ brA, accent.R, accent.G, accent.B }));
                    expander.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{ static_cast<uint8_t>(bgA / 2), accent.R, accent.G, accent.B }));
                }
                else if (ctrl)
                {
                    ctrl.Background(Media::SolidColorBrush(winrt::Windows::UI::Color{ bgA, accent.R, accent.G, accent.B }));
                }
            }
            catch (...) {}
        });
        timer.Start();
    }

    // Matches MainPage.xbf ScrollViewer (Margin=SmallTopMargin 0,12,0,0) + ContentFrame (Margin=MediumLeftMediumRightLargeBottomMargin 24,0,24,40)
    inline Controls::ScrollViewer WrapScrollPage(Controls::StackPanel const& cardsPanel)
    {
        cardsPanel.Spacing(kCardGap);
        cardsPanel.Margin(Xaml::Thickness{ kMediumMargin, 0, 28.0, kLargeMargin });

        Controls::ScrollViewer sv;
        sv.Margin(Xaml::Thickness{ 0, kSmallMargin, 0, 0 });
        sv.Content(cardsPanel);
        return sv;
    }
}
