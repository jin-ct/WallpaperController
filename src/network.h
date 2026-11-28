#pragma once

#include <string>

namespace wc {

struct BingDownloadResult {
    bool success = false;
    std::wstring imagePath;
    std::wstring copyright;
    std::wstring error;
};

BingDownloadResult DownloadBingWallpaper(const std::wstring& destinationPath,
                                         int width = 1920, int height = 1080);

} // namespace wc
