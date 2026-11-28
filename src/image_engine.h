#pragma once

#include "config.h"

#include <Windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <memory>
#include <string>

namespace wc {

class ImageRenderer {
public:
    bool SetForeground(const std::wstring& path, std::wstring& error);
    void ClearForeground();
    bool HasForeground() const {
        return foreground_ != nullptr;
    }

    bool SetBackground(const std::wstring& path, bool forceReload,
                       std::wstring& error);
    void ClearBackground();

    std::unique_ptr<Gdiplus::Bitmap> Render(const AppConfig& config, int width,
                                            int height, bool showPlaceholder) const;

private:
    std::unique_ptr<Gdiplus::Bitmap> foreground_;
    std::wstring foregroundPath_;
    std::unique_ptr<Gdiplus::Bitmap> background_;
    std::wstring backgroundPath_;
};

std::unique_ptr<Gdiplus::Bitmap> LoadImage(const std::wstring& path,
                                           std::wstring& error);
bool SavePng(Gdiplus::Bitmap& bitmap, const std::wstring& path,
             std::wstring& error);
bool SaveBmp(Gdiplus::Bitmap& bitmap, const std::wstring& path,
             std::wstring& error);
bool ApplyDesktopWallpaper(const std::wstring& path, std::wstring& error);
void PrimaryScreenSize(int& width, int& height);

} // namespace wc
