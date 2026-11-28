#include "network.h"

#include <Windows.h>

#include <filesystem>
#include <iostream>
#include <string>

int wmain(int argc, wchar_t** argv) {
    const std::wstring destination =
        argc > 1 ? argv[1] : L"bing_smoke.jpg";
    const auto result = wc::DownloadBingWallpaper(destination);
    if (!result.success) {
        std::wcerr << L"Bing download failed: " << result.error << L'\n';
        return 1;
    }
    std::error_code error;
    const auto size = std::filesystem::file_size(destination, error);
    if (error || size < 4096) {
        std::wcerr << L"Bing download produced an invalid cache file.\n";
        return 1;
    }
    std::wcout << L"Bing download passed. File: " << destination
               << L"; bytes: " << size << L"; caption: " << result.copyright
               << L'\n';
    return 0;
}
