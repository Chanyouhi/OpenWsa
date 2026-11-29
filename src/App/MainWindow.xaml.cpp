#include "pch.h"
#include "MainWindow.xaml.h"

#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

namespace winrt
{
    using namespace Microsoft::UI::Xaml;
}

namespace winrt::OpenWsaSettings::implementation
{
    MainWindow::MainWindow()
    {
        InitializeComponent();
        Title(L"OpenWsaSettings");
        try
        {
            AppWindow().Resize({ 1200, 800 });
        }
        catch (...)
        {
        }
    }
}
