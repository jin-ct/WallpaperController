#include "app.h"

#include <Windows.h>
#include <objbase.h>
#include <objidl.h>
#include <gdiplus.h>

#include <string>

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    const std::wstring arguments = commandLine ? commandLine : L"";
    const bool startHidden =
        arguments.find(L"--autostart") != std::wstring::npos ||
        arguments.find(L"/autostart") != std::wstring::npos;

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                   COINIT_DISABLE_OLE1DDE);
    Gdiplus::GdiplusStartupInput gdiplusInput{};
    ULONG_PTR gdiplusToken = 0;
    if (Gdiplus::GdiplusStartup(&gdiplusToken, &gdiplusInput, nullptr) !=
        Gdiplus::Ok) {
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
        MessageBoxW(nullptr, L"无法初始化图像系统 (GDI+)。", L"倒计时壁纸",
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    const int result = wc::RunApplication(instance, startHidden);
    Gdiplus::GdiplusShutdown(gdiplusToken);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    return result;
}
