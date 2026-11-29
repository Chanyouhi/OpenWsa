#include "pch.h"
#include "../Common/OpenWsaI18n.h"
#include "ControlCenterFlyout.h"
#include "UiTheme.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Text.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>

#include <cmath>
#include <cstdio>

using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
using XamlEllipse = winrt::Microsoft::UI::Xaml::Shapes::Ellipse;
using namespace OpenWsaSettings::Backend;

namespace OpenWsaSettings::UI
{
    namespace
    {
        std::wstring FormatPowerBadge()
        {
            SYSTEM_POWER_STATUS sps{};
            if (!GetSystemPowerStatus(&sps))
                return openwsa::i18n::Tr(L"电源正常");
            if (sps.BatteryFlag == 128 || sps.BatteryLifePercent == 255)
                return openwsa::i18n::Tr(L"交流电源");
            std::wstring pct = std::to_wstring(sps.BatteryLifePercent) + L"%";
            if (sps.ACLineStatus == 1)
                return openwsa::i18n::Tr(L"充电中 ") + pct;
            return openwsa::i18n::Tr(L"电池 ") + pct;
        }

        void AddBridgeSearch(
            std::vector<SearchEntry>* outSearch,
            wchar_t const* title,
            wchar_t const* subtitle,
            wchar_t const* keywords,
            wchar_t const* glyph,
            Expander const& parentExp,
            FrameworkElement const& target)
        {
            if (!outSearch) return;
            SearchEntry e{};
            e.tabId = L"system";
            e.tabTitle = openwsa::i18n::Tr(L"系统");
            e.title = title;
            e.subtitle = subtitle ? subtitle : L"";
            e.keywords = ToLowerCopy(std::wstring(title) + L" " + (subtitle ? subtitle : L"") + L" " + (keywords ? keywords : L""));
            e.glyph = glyph ? glyph : L"\uE9E9";
            e.parentExpander = parentExp;
            e.targetElement = target;
            outSearch->push_back(std::move(e));
        }

        Button MakeMediaIconBtn(wchar_t const* glyph, FontIcon* outIcon = nullptr)
        {
            Button b;
            b.Padding(Thickness{ 8, 6, 8, 6 });
            b.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
            b.Background(SolidColorBrush(Windows::UI::Color{ 0, 0, 0, 0 }));
            b.BorderThickness(Thickness{ 0, 0, 0, 0 });
            FontIcon ic;
            ic.FontFamily(FontFamily(L"Segoe Fluent Icons, Segoe MDL2 Assets"));
            ic.Glyph(glyph);
            ic.FontSize(13.5);
            b.Content(ic);
            if (outIcon) *outIcon = ic;
            return b;
        }
    }

    UIElement BuildHostBridgeCard(
        std::shared_ptr<SystemUiHostBridge> const& bridge,
        ControlCenterHandles* outHandles,
        std::vector<SearchEntry>* outSearch)
    {
        ControlCenterHandles h{};
        StackPanel body;

        // 1. Bidirectional Airplane Mode Row
        Grid airplaneRow{ nullptr };
        {
            StackPanel mid;
            mid.Spacing(2.0);
            mid.Children().Append(MakeTitleText(openwsa::i18n::Tr(L"飞行模式（双向同步 Windows）")));
            auto sub = MakeSubtitleText(openwsa::i18n::Tr(L"电脑与 Android 任一端开关飞行模式，另一端自动实时同步"));
            h.AirplaneSubText = sub;
            mid.Children().Append(sub);

            ToggleSwitch ts{ nullptr };
            auto toggleWrap = MakeLeftLabelToggle(ts, false, true, kExpanderToggleRight);
            h.AirplaneToggle = ts;
            airplaneRow = MakeSettingRow(L"\uE709", mid, toggleWrap, false,
                                         Thickness{ 0, kSmallMargin, 0, kSmallMargin });
            body.Children().Append(airplaneRow);
        }

        body.Children().Append(MakeDivider(-70.0));

        // 2. Bidirectional System Volume Row
        Grid volumeRow{ nullptr };
        {
            StackPanel mid;
            mid.Spacing(2.0);
            mid.Children().Append(MakeTitleText(openwsa::i18n::Tr(L"系统声音（双向桥接 Windows 音量）")));
            mid.Children().Append(MakeSubtitleText(openwsa::i18n::Tr(L"与任务栏、键盘音量键 1:1 双向联动，无双重衰减")));

            StackPanel rightVol;
            rightVol.Orientation(Orientation::Horizontal);
            rightVol.Spacing(8.0);
            rightVol.VerticalAlignment(VerticalAlignment::Center);
            rightVol.Margin(Thickness{ 0, 0, kExpanderContentRight, 0 });

            Button muteBtn = MakeMediaIconBtn(L"\uE767", &h.MuteGlyph);
            rightVol.Children().Append(muteBtn);

            Slider slider;
            slider.Width(150.0);
            slider.Minimum(0.0);
            slider.Maximum(100.0);
            slider.Value(100.0);
            slider.VerticalAlignment(VerticalAlignment::Center);
            rightVol.Children().Append(slider);

            TextBlock pctTb;
            pctTb.Text(L"100%");
            pctTb.Width(38.0);
            pctTb.FontSize(13.0);
            pctTb.HorizontalTextAlignment(TextAlignment::Right);
            pctTb.VerticalAlignment(VerticalAlignment::Center);
            rightVol.Children().Append(pctTb);

            h.MuteButton = muteBtn;
            h.VolumeSlider = slider;
            h.VolumePctText = pctTb;

            volumeRow = MakeSettingRow(L"\uE767", mid, rightVol, false,
                                       Thickness{ 0, kSmallMargin, 0, kSmallMargin });
            body.Children().Append(volumeRow);
        }

        body.Children().Append(MakeDivider(-70.0));

        // 3. Media SMTC Row
        Grid mediaRow{ nullptr };
        {
            StackPanel mid;
            mid.Spacing(2.0);
            auto mTitle = MakeTitleText(openwsa::i18n::Tr(L"当前无 Android 媒体播放"));
            auto mArtist = MakeSubtitleText(openwsa::i18n::Tr(L"Android 媒体播放自动同步至 Windows 11 系统媒体控制 (SMTC)"));
            h.MediaTitleText = mTitle;
            h.MediaArtistText = mArtist;
            mid.Children().Append(mTitle);
            mid.Children().Append(mArtist);

            StackPanel mediaBtns;
            mediaBtns.Orientation(Orientation::Horizontal);
            mediaBtns.Spacing(4.0);
            mediaBtns.VerticalAlignment(VerticalAlignment::Center);
            mediaBtns.Margin(Thickness{ 0, 0, kExpanderContentRight, 0 });
            h.MediaPrevBtn = MakeMediaIconBtn(L"\uE892");
            h.MediaPlayBtn = MakeMediaIconBtn(L"\uE768", &h.MediaPlayGlyph);
            h.MediaNextBtn = MakeMediaIconBtn(L"\uE893");
            mediaBtns.Children().Append(h.MediaPrevBtn);
            mediaBtns.Children().Append(h.MediaPlayBtn);
            mediaBtns.Children().Append(h.MediaNextBtn);

            mediaRow = MakeSettingRow(L"\uE8D6", mid, mediaBtns, false,
                                      Thickness{ 0, kSmallMargin, 0, kSmallMargin });
            body.Children().Append(mediaRow);
        }

        body.Children().Append(MakeDivider(-70.0));

        // 4. Privacy AppOps Row
        Grid privacyRow{ nullptr };
        {
            StackPanel mid;
            mid.Spacing(2.0);
            mid.Children().Append(MakeTitleText(openwsa::i18n::Tr(L"隐私权限实时监测")));
            auto privSub = MakeSubtitleText(openwsa::i18n::Tr(L"当前无应用调用麦克风、摄像头或定位"));
            h.PrivacyStatusText = privSub;
            mid.Children().Append(privSub);

            XamlEllipse privDot;
            privDot.Width(10.0);
            privDot.Height(10.0);
            privDot.Fill(SolidColorBrush(Windows::UI::Color{ 255, 52, 168, 83 }));
            privDot.VerticalAlignment(VerticalAlignment::Center);
            privDot.Margin(Thickness{ 0, 0, kExpanderContentRight + 4.0, 0 });
            h.PrivacyDot = privDot;

            privacyRow = MakeSettingRow(L"\uE72E", mid, privDot, false,
                                        Thickness{ 0, kSmallMargin, 0, kSmallMargin });
            body.Children().Append(privacyRow);
        }

        body.Children().Append(MakeDivider(-70.0));

        // 5. Windows Hello Biometric Bridge Row
        Grid helloRow{ nullptr };
        {
            StackPanel mid;
            mid.Spacing(2.0);
            mid.Children().Append(MakeTitleText(openwsa::i18n::Tr(L"Windows Hello 生物识别桥接")));
            auto helloSub = MakeSubtitleText(openwsa::i18n::Tr(L"Android 生物识别弹窗自动桥接至本机 Windows Hello（指纹 / 人脸 / PIN）"));
            h.HelloStatusText = helloSub;
            mid.Children().Append(helloSub);

            Button testBtn;
            testBtn.Content(box_value(openwsa::i18n::Tr(L"测试验证")));
            testBtn.CornerRadius(CornerRadius{ 6, 6, 6, 6 });
            testBtn.Padding(Thickness{ 14, 6, 14, 6 });
            testBtn.Margin(Thickness{ 0, 0, kExpanderContentRight, 0 });
            h.HelloTestButton = testBtn;

            helloRow = MakeSettingRow(L"\uE928", mid, testBtn, false,
                                      Thickness{ 0, kSmallMargin, 0, kSmallMargin });
            body.Children().Append(helloRow);
        }

        // 0. Auto-follow theme & live bridge summary note at top of expander body
        {
            auto sumTb = MakeSubtitleText(openwsa::i18n::Tr(L"主题色 (Material You) 与深浅外观自动跟随 Windows 11 · 等待连接 OpenWsaSystemUI..."));
            sumTb.Margin(Thickness{ 0, kSmallMargin, kExpanderContentRight, kSmallMargin });
            h.SummaryText = sumTb;
            body.Children().InsertAt(0, MakeDivider(-70.0));
            body.Children().InsertAt(0, sumTb);
        }

        auto exp = MakeWsaExpander(
            L"\uE9E9",
            openwsa::i18n::Tr(L"Windows 原生桥接"),
            body,
            true,
            winrt::hstring{ FormatPowerBadge() },
            &h.PowerBadgeText);
        exp.Margin(Thickness{ 0, 0, 0, kSmallMargin });
        h.BridgeExpander = exp;

        // Register searchable entries
        AddBridgeSearch(outSearch, openwsa::i18n::Tr(L"Windows 原生桥接"), openwsa::i18n::Tr(L"OpenWsaSystemUI 飞行模式、声音、媒体、隐私与 Windows Hello 桥接"), L"systemui bridge control center 控制中心 桥接 主题", L"\uE9E9", exp, exp);
        AddBridgeSearch(outSearch, openwsa::i18n::Tr(L"飞行模式（双向同步 Windows）"), openwsa::i18n::Tr(L"电脑与 Android 双向同步飞行模式"), L"airplane mode 飞行模式 网络", L"\uE709", exp, airplaneRow);
        AddBridgeSearch(outSearch, openwsa::i18n::Tr(L"系统声音（双向桥接 Windows 音量）"), openwsa::i18n::Tr(L"与 Windows 任务栏/键盘音量 1:1 实时同步"), L"volume audio sound 音量 声音 静音", L"\uE767", exp, volumeRow);
        AddBridgeSearch(outSearch, openwsa::i18n::Tr(L"媒体播放控制 (SMTC)"), openwsa::i18n::Tr(L"Android 媒体同步至 Windows 11 系统媒体卡片"), L"media smtc music 媒体 音乐 播放", L"\uE8D6", exp, mediaRow);
        AddBridgeSearch(outSearch, openwsa::i18n::Tr(L"隐私权限实时监测"), openwsa::i18n::Tr(L"实时监测 Android 麦克风、摄像头、定位调用"), L"privacy appops mic camera location 隐私 麦克风 摄像头 定位", L"\uE72E", exp, privacyRow);
        AddBridgeSearch(outSearch, openwsa::i18n::Tr(L"Windows Hello 生物识别桥接"), openwsa::i18n::Tr(L"指纹、人脸、PIN 桥接"), L"windows hello biometric fingerprint face pin 指纹 人脸 生物识别", L"\uE928", exp, helloRow);

        // Wire interactive actions
        if (bridge)
        {
            auto suppress = h.SuppressCallbacks;
            h.AirplaneToggle.Toggled([bridge, suppress](auto const& sender, auto const&)
            {
                if (*suppress) return;
                if (auto ts = sender.try_as<ToggleSwitch>())
                {
                    bridge->SetAirplaneModeBidirectional(ts.IsOn());
                }
            });

            h.MuteButton.Click([bridge](auto const&, auto const&)
            {
                auto s = bridge->GetSnapshot();
                bridge->SetVolumeBidirectional(s.volumePercent, !s.volumeMuted);
            });

            auto pctText = h.VolumePctText;
            h.VolumeSlider.ValueChanged([bridge, suppress, pctText](auto const&, Primitives::RangeBaseValueChangedEventArgs const& e)
            {
                int v = static_cast<int>(std::lround(e.NewValue()));
                if (pctText) pctText.Text(std::to_wstring(v) + L"%");
                if (*suppress) return;
                auto s = bridge->GetSnapshot();
                bridge->SetVolumeBidirectional(v, s.volumeMuted && v == 0);
            });

            h.MediaPrevBtn.Click([bridge](auto const&, auto const&) { bridge->SendMediaCommand(L"prev"); });
            h.MediaPlayBtn.Click([bridge](auto const&, auto const&) { bridge->SendMediaCommand(L"toggle"); });
            h.MediaNextBtn.Click([bridge](auto const&, auto const&) { bridge->SendMediaCommand(L"next"); });

            auto helloSub = h.HelloStatusText;
            h.HelloTestButton.Click([bridge, helloSub](auto const&, auto const&)
            {
                auto dq = Microsoft::UI::Dispatching::DispatcherQueue::GetForCurrentThread();
                if (helloSub) helloSub.Text(openwsa::i18n::Tr(L"正在唤起 Windows Hello 验证窗口..."));
                bridge->TestWindowsHello([dq, helloSub](bool verified, std::wstring msg)
                {
                    if (dq)
                    {
                        dq.TryEnqueue([helloSub, verified, msg]()
                        {
                            if (helloSub)
                                helloSub.Text(verified ? openwsa::i18n::Tr(L"Windows Hello 身份验证成功 ✓") : msg);
                        });
                    }
                });
            });
        }

        if (outHandles) *outHandles = h;
        return exp;
    }

    void UpdateControlCenterUi(
        ControlCenterHandles const& h,
        SysUiSnapshot const& snap,
        bool /*isLight*/,
        Windows::UI::Color /*accentColor*/)
    {
        const bool privacyActive = !snap.privacyMic.empty() || !snap.privacyCam.empty() || !snap.privacyLoc.empty();

        if (h.SummaryText)
        {
            if (snap.connected)
            {
                wchar_t buf[160]{};
                double mb = static_cast<double>(snap.pssKb) / 1024.0;
                swprintf_s(buf, openwsa::i18n::Tr(L"主题色 (#%s) 与深浅外观自动跟随 Windows 11 · 已连接 OpenWsaSystemUI (%.1f MB)"),
                           snap.accentHex.c_str(), mb);
                h.SummaryText.Text(buf);
            }
            else
            {
                h.SummaryText.Text(openwsa::i18n::Tr(L"主题色与深浅外观自动跟随 Windows 11 · 子系统未运行或连接中"));
            }
        }

        if (h.PowerBadgeText)
        {
            h.PowerBadgeText.Text(FormatPowerBadge());
        }

        if (h.SuppressCallbacks)
            *h.SuppressCallbacks = true;

        if (h.AirplaneToggle && h.AirplaneToggle.IsOn() != snap.airplaneMode)
        {
            h.AirplaneToggle.IsOn(snap.airplaneMode);
        }
        if (h.AirplaneSubText)
        {
            h.AirplaneSubText.Text(snap.airplaneMode
                ? openwsa::i18n::Tr(L"当前已开启（Windows 与 Android 已同步断开无线电）")
                : openwsa::i18n::Tr(L"电脑与 Android 任一端开关飞行模式，另一端自动实时同步"));
        }

        if (h.MuteGlyph)
        {
            h.MuteGlyph.Glyph(snap.volumeMuted || snap.volumePercent == 0 ? L"\uE74F" : L"\uE767");
        }
        if (h.VolumeSlider)
        {
            h.VolumeSlider.Value(static_cast<double>(snap.volumePercent));
        }
        if (h.VolumePctText)
        {
            h.VolumePctText.Text(std::to_wstring(snap.volumePercent) + L"%");
        }

        if (h.SuppressCallbacks)
            *h.SuppressCallbacks = false;

        if (h.MediaTitleText && h.MediaArtistText && h.MediaPlayGlyph)
        {
            if (snap.mediaTitle.empty() && snap.mediaPkg.empty())
            {
                h.MediaTitleText.Text(openwsa::i18n::Tr(L"当前无 Android 媒体播放"));
                h.MediaArtistText.Text(openwsa::i18n::Tr(L"Android 媒体播放自动同步至 Windows 11 系统媒体控制 (SMTC)"));
                h.MediaPlayGlyph.Glyph(L"\uE768");
            }
            else
            {
                h.MediaTitleText.Text(snap.mediaTitle.empty() ? snap.mediaPkg : snap.mediaTitle);
                h.MediaArtistText.Text(snap.mediaArtist.empty() ? snap.mediaPkg : snap.mediaArtist);
                h.MediaPlayGlyph.Glyph(snap.mediaPlaying ? L"\uE769" : L"\uE768");
            }
        }

        if (h.PrivacyDot && h.PrivacyStatusText)
        {
            if (!privacyActive)
            {
                h.PrivacyDot.Fill(SolidColorBrush(Windows::UI::Color{ 255, 52, 168, 83 }));
                h.PrivacyStatusText.Text(openwsa::i18n::Tr(L"当前无应用调用麦克风、摄像头或定位"));
            }
            else
            {
                h.PrivacyDot.Fill(SolidColorBrush(Windows::UI::Color{ 255, 245, 158, 11 }));
                std::wstring msg = openwsa::i18n::Tr(L"正在调用：");
                bool first = true;
                auto appendGroup = [&](wchar_t const* label, std::vector<std::wstring> const& pkgs) {
                    if (pkgs.empty()) return;
                    if (!first) msg += L" · ";
                    first = false;
                    msg += label;
                    msg += L"(" + pkgs[0];
                    if (pkgs.size() > 1) msg += L"+" + std::to_wstring(pkgs.size() - 1);
                    msg += L")";
                };
                appendGroup(openwsa::i18n::Tr(L"麦克风"), snap.privacyMic);
                appendGroup(openwsa::i18n::Tr(L"摄像头"), snap.privacyCam);
                appendGroup(openwsa::i18n::Tr(L"定位"), snap.privacyLoc);
                h.PrivacyStatusText.Text(msg);
            }
        }
    }
}
