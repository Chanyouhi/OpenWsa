#pragma once
#include "MainWindow.g.h"
#include "pch.h"

namespace winrt::OpenWsaSettings::implementation
{
    struct MainWindow : MainWindowT<MainWindow>
    {
        MainWindow();
    };
}

namespace winrt::OpenWsaSettings::factory_implementation
{
    struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow>
    {
    };
}
