#pragma once

#include "../Backend/SystemUiHostBridge.h"
#include "Pages.h"

#include <memory>
#include <vector>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.h>

namespace OpenWsaSettings::UI
{
    struct ControlCenterHandles
    {
        winrt::Microsoft::UI::Xaml::Controls::Expander BridgeExpander{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock SummaryText{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock PowerBadgeText{ nullptr };

        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch AirplaneToggle{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock AirplaneSubText{ nullptr };

        winrt::Microsoft::UI::Xaml::Controls::Button MuteButton{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::FontIcon MuteGlyph{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Slider VolumeSlider{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock VolumePctText{ nullptr };

        winrt::Microsoft::UI::Xaml::Controls::TextBlock MediaTitleText{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock MediaArtistText{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button MediaPrevBtn{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button MediaPlayBtn{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::FontIcon MediaPlayGlyph{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button MediaNextBtn{ nullptr };

        winrt::Microsoft::UI::Xaml::Shapes::Ellipse PrivacyDot{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock PrivacyStatusText{ nullptr };

        winrt::Microsoft::UI::Xaml::Controls::Button HelloTestButton{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock HelloStatusText{ nullptr };

        std::shared_ptr<bool> SuppressCallbacks = std::make_shared<bool>(false);
    };

    // Builds the clean "Windows 原生桥接" Expander card inside the System page.
    // Theme accent (Material You) & Dark/Light mode silently follow Windows 11 automatically (zero extra toggles).
    winrt::Microsoft::UI::Xaml::UIElement BuildHostBridgeCard(
        std::shared_ptr<OpenWsaSettings::Backend::SystemUiHostBridge> const& bridge,
        ControlCenterHandles* outHandles,
        std::vector<SearchEntry>* outSearch = nullptr);

    void UpdateControlCenterUi(
        ControlCenterHandles const& h,
        OpenWsaSettings::Backend::SysUiSnapshot const& snap,
        bool isLight,
        winrt::Windows::UI::Color accentColor);
}
