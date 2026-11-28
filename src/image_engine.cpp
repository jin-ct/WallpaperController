#include "image_engine.h"

#include "util.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <vector>

namespace wc {
namespace {

using Gdiplus::Bitmap;
using Gdiplus::Color;
using Gdiplus::Graphics;
using Gdiplus::Rect;
using Gdiplus::RectF;
using Gdiplus::REAL;

Color ColorFromArgb(std::uint8_t alpha, std::uint8_t red, std::uint8_t green,
                    std::uint8_t blue) {
    return Color(alpha, red, green, blue);
}

Color RgbColor(std::uint32_t rgb, std::uint8_t alpha = 255) {
    return ColorFromArgb(alpha, static_cast<std::uint8_t>((rgb >> 16) & 0xFF),
                         static_cast<std::uint8_t>((rgb >> 8) & 0xFF),
                         static_cast<std::uint8_t>(rgb & 0xFF));
}

void AddRoundedRectangle(Gdiplus::GraphicsPath& path, const RectF& rect,
                         REAL radius) {
    const REAL diameter =
        std::min({radius * 2.0f, rect.Width, rect.Height});
    if (diameter <= 1.0f) {
        path.AddRectangle(rect);
        return;
    }
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter, rect.Y, diameter, diameter,
                270.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter,
                rect.Y + rect.Height - diameter, diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.Y + rect.Height - diameter, diameter, diameter,
                90.0f, 90.0f);
    path.CloseFigure();
}

void DrawCover(Graphics& graphics, Bitmap& image, int width, int height) {
    const REAL scale =
        std::max(static_cast<REAL>(width) / image.GetWidth(),
                 static_cast<REAL>(height) / image.GetHeight());
    const REAL drawWidth = image.GetWidth() * scale;
    const REAL drawHeight = image.GetHeight() * scale;
    const REAL x = (width - drawWidth) / 2.0f;
    const REAL y = (height - drawHeight) / 2.0f;
    graphics.DrawImage(&image, RectF(x, y, drawWidth, drawHeight), 0.0f, 0.0f,
                       static_cast<REAL>(image.GetWidth()),
                       static_cast<REAL>(image.GetHeight()), Gdiplus::UnitPixel);
}

bool BlurBitmap(Bitmap& bitmap, float radius) {
    const int width = static_cast<int>(bitmap.GetWidth());
    const int height = static_cast<int>(bitmap.GetHeight());
    const int amount =
        std::clamp(static_cast<int>(std::round(radius)), 1,
                   std::max(1, std::min(width, height) / 3));
    if (width <= 1 || height <= 1 || amount <= 0) {
        return true;
    }

    Gdiplus::BitmapData data{};
    const Rect lockRect(0, 0, width, height);
    if (bitmap.LockBits(&lockRect, Gdiplus::ImageLockModeRead |
                                         Gdiplus::ImageLockModeWrite,
                        PixelFormat32bppPARGB, &data) != Gdiplus::Ok) {
        return false;
    }
    const int stride = std::abs(data.Stride);
    std::vector<std::uint32_t> first(
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
    std::vector<std::uint32_t> second(first.size());
    for (int y = 0; y < height; ++y) {
        const auto* source =
            reinterpret_cast<const std::uint8_t*>(data.Scan0) + y * stride;
        std::copy_n(reinterpret_cast<const std::uint32_t*>(source), width,
                    first.data() + static_cast<std::size_t>(y) * width);
    }

    auto clampIndex = [](int value, int limit) {
        return std::clamp(value, 0, limit - 1);
    };

    constexpr int passes = 3;
    auto* source = &first;
    auto* destination = &second;
    const std::uint64_t divisor =
        static_cast<std::uint64_t>(amount * 2 + 1);
    for (int pass = 0; pass < passes; ++pass) {
        for (int y = 0; y < height; ++y) {
            std::uint64_t blue = 0;
            std::uint64_t green = 0;
            std::uint64_t red = 0;
            std::uint64_t alpha = 0;
            const std::size_t row = static_cast<std::size_t>(y) * width;
            for (int k = -amount; k <= amount; ++k) {
                const std::uint32_t pixel =
                    (*source)[row + static_cast<std::size_t>(clampIndex(k, width))];
                blue += pixel & 0xFF;
                green += (pixel >> 8) & 0xFF;
                red += (pixel >> 16) & 0xFF;
                alpha += (pixel >> 24) & 0xFF;
            }
            for (int x = 0; x < width; ++x) {
                (*destination)[row + static_cast<std::size_t>(x)] =
                    static_cast<std::uint32_t>(blue / divisor) |
                    (static_cast<std::uint32_t>(green / divisor) << 8) |
                    (static_cast<std::uint32_t>(red / divisor) << 16) |
                    (static_cast<std::uint32_t>(alpha / divisor) << 24);

                const std::uint32_t added =
                    (*source)[row + static_cast<std::size_t>(
                                        clampIndex(x + amount + 1, width))];
                const std::uint32_t removed =
                    (*source)[row + static_cast<std::size_t>(
                                        clampIndex(x - amount, width))];
                // Keep the subtraction signed. Subtracting two unsigned byte
                // channels can wrap when the incoming pixel is darker and was
                // the source of visible noise and vertical stripping.
                blue += static_cast<std::int64_t>(added & 0xFF) -
                        static_cast<std::int64_t>(removed & 0xFF);
                green += static_cast<std::int64_t>((added >> 8) & 0xFF) -
                         static_cast<std::int64_t>((removed >> 8) & 0xFF);
                red += static_cast<std::int64_t>((added >> 16) & 0xFF) -
                       static_cast<std::int64_t>((removed >> 16) & 0xFF);
                alpha += static_cast<std::int64_t>((added >> 24) & 0xFF) -
                         static_cast<std::int64_t>((removed >> 24) & 0xFF);
            }
        }

        for (int x = 0; x < width; ++x) {
            std::uint64_t blue = 0;
            std::uint64_t green = 0;
            std::uint64_t red = 0;
            std::uint64_t alpha = 0;
            for (int k = -amount; k <= amount; ++k) {
                const std::uint32_t pixel = (*destination)[
                    static_cast<std::size_t>(clampIndex(k, height)) * width + x];
                blue += pixel & 0xFF;
                green += (pixel >> 8) & 0xFF;
                red += (pixel >> 16) & 0xFF;
                alpha += (pixel >> 24) & 0xFF;
            }
            for (int y = 0; y < height; ++y) {
                (*source)[static_cast<std::size_t>(y) * width + x] =
                    static_cast<std::uint32_t>(blue / divisor) |
                    (static_cast<std::uint32_t>(green / divisor) << 8) |
                    (static_cast<std::uint32_t>(red / divisor) << 16) |
                    (static_cast<std::uint32_t>(alpha / divisor) << 24);

                const std::uint32_t added = (*destination)[
                    static_cast<std::size_t>(clampIndex(y + amount + 1, height)) *
                        width + x];
                const std::uint32_t removed = (*destination)[
                    static_cast<std::size_t>(clampIndex(y - amount, height)) * width +
                    x];
                blue += static_cast<std::int64_t>(added & 0xFF) -
                        static_cast<std::int64_t>(removed & 0xFF);
                green += static_cast<std::int64_t>((added >> 8) & 0xFF) -
                         static_cast<std::int64_t>((removed >> 8) & 0xFF);
                red += static_cast<std::int64_t>((added >> 16) & 0xFF) -
                       static_cast<std::int64_t>((removed >> 16) & 0xFF);
                alpha += static_cast<std::int64_t>((added >> 24) & 0xFF) -
                         static_cast<std::int64_t>((removed >> 24) & 0xFF);
            }
        }
    }

    for (int y = 0; y < height; ++y) {
        auto* target =
            reinterpret_cast<std::uint8_t*>(data.Scan0) + y * stride;
        std::copy_n(first.data() + static_cast<std::size_t>(y) * width, width,
                    reinterpret_cast<std::uint32_t*>(target));
    }
    bitmap.UnlockBits(&data);
    return true;
}

bool ApplyVerticalFade(Bitmap& bitmap, float peakOpacity, float power) {
    Gdiplus::BitmapData data{};
    const Rect lockRect(0, 0, static_cast<INT>(bitmap.GetWidth()),
                        static_cast<INT>(bitmap.GetHeight()));
    if (bitmap.LockBits(&lockRect, Gdiplus::ImageLockModeRead |
                                         Gdiplus::ImageLockModeWrite,
                        PixelFormat32bppPARGB, &data) != Gdiplus::Ok) {
        return false;
    }
    const int width = static_cast<int>(bitmap.GetWidth());
    const int height = static_cast<int>(bitmap.GetHeight());
    const int stride = std::abs(data.Stride);
    for (int y = 0; y < height; ++y) {
        const float normalized =
            height <= 1 ? 0.0f : static_cast<float>(y) / (height - 1);
        const float factor =
            peakOpacity * std::pow(std::max(0.0f, 1.0f - normalized), power);
        auto* row = reinterpret_cast<std::uint32_t*>(
            reinterpret_cast<std::uint8_t*>(data.Scan0) + y * stride);
        for (int x = 0; x < width; ++x) {
            const std::uint32_t pixel = row[x];
            const auto scale = [factor](std::uint32_t channel) {
                return static_cast<std::uint32_t>(
                    std::clamp(channel * factor, 0.0f, 255.0f));
            };
            row[x] = scale(pixel & 0xFF) |
                     (scale((pixel >> 8) & 0xFF) << 8) |
                     (scale((pixel >> 16) & 0xFF) << 16) |
                     (scale((pixel >> 24) & 0xFF) << 24);
        }
    }
    bitmap.UnlockBits(&data);
    return true;
}

void DrawForeground(Graphics& graphics, Bitmap& foreground,
                    const AppConfig& config, int canvasWidth, int canvasHeight) {
    const REAL canvasW = static_cast<REAL>(canvasWidth);
    const REAL canvasH = static_cast<REAL>(canvasHeight);
    const REAL fitScale =
        std::min(canvasW / foreground.GetWidth(), canvasH / foreground.GetHeight());
    const REAL scale = fitScale * static_cast<REAL>(config.scalePercent / 100.0);
    const REAL width = foreground.GetWidth() * scale;
    const REAL height = foreground.GetHeight() * scale;
    const REAL centerX =
        canvasW * 0.5f + canvasW * static_cast<REAL>(config.offsetXPercent / 100.0);
    const REAL centerY =
        canvasH * 0.5f + canvasH * static_cast<REAL>(config.offsetYPercent / 100.0);
    const RectF destination(centerX - width / 2.0f, centerY - height / 2.0f,
                            width, height);
    const REAL radius =
        std::min(width, height) * static_cast<REAL>(config.cornerPercent / 100.0);

    if (config.shadowPercent > 0.01) {
        auto shadow = std::make_unique<Bitmap>(
            canvasWidth, canvasHeight, PixelFormat32bppPARGB);
        {
            Graphics shadowGraphics(shadow.get());
            shadowGraphics.Clear(Color(0, 0, 0, 0));
            const REAL strength =
                static_cast<REAL>(config.shadowPercent / 100.0);
            const REAL minimumDimension = std::min(width, height);
            const REAL shadowOffset =
                std::max(3.0f, minimumDimension * (0.008f + 0.030f * strength));
            const REAL shadowSpread =
                minimumDimension * (0.003f + 0.015f * strength);
            RectF shadowRect = destination;
            shadowRect.X += shadowOffset * 0.45f - shadowSpread;
            shadowRect.Y += shadowOffset - shadowSpread;
            shadowRect.Width += shadowSpread * 2.0f;
            shadowRect.Height += shadowSpread * 2.0f;
            Gdiplus::GraphicsPath shadowPath;
            AddRoundedRectangle(shadowPath, shadowRect, radius);
            Gdiplus::SolidBrush shadowBrush(ColorFromArgb(
                static_cast<std::uint8_t>(
                    std::clamp(45.0 + config.shadowPercent * 1.85, 0.0, 230.0)),
                static_cast<std::uint8_t>((config.shadowColor >> 16) & 0xFF),
                static_cast<std::uint8_t>((config.shadowColor >> 8) & 0xFF),
                static_cast<std::uint8_t>(config.shadowColor & 0xFF)));
            shadowGraphics.FillPath(&shadowBrush, &shadowPath);
            shadowGraphics.Flush();
        }
        // GDI+ requires the Graphics instance to be released before LockBits
        // rewrites the same bitmap. Otherwise some drivers return striped pixels.
        BlurBitmap(*shadow,
                   std::max(4.0f, std::min(width, height) *
                                      (0.004f +
                                       static_cast<REAL>(
                                           config.shadowPercent / 100.0) *
                                           0.026f)));
        graphics.DrawImage(shadow.get(), 0, 0);
    }

    if (config.reflection) {
        const REAL reflectionHeight =
            std::min(height * 0.52f, canvasH - destination.GetBottom());
        if (reflectionHeight > 3.0f) {
            const int reflectionWidth = std::max(1, static_cast<int>(width));
            const int reflectionPixels =
                std::max(1, static_cast<int>(reflectionHeight));
            auto mirrored =
                std::make_unique<Bitmap>(reflectionWidth,
                                         std::max(1, static_cast<int>(height)),
                                         PixelFormat32bppPARGB);
            {
                Graphics reflectionGraphics(mirrored.get());
                reflectionGraphics.Clear(Color(0, 0, 0, 0));
                reflectionGraphics.SetInterpolationMode(
                    Gdiplus::InterpolationModeHighQualityBicubic);
                Gdiplus::GraphicsPath reflectionShape;
                AddRoundedRectangle(
                    reflectionShape,
                    RectF(0.0f, 0.0f, width, static_cast<REAL>(height)),
                    radius);
                reflectionGraphics.SetClip(&reflectionShape);
                reflectionGraphics.TranslateTransform(0.0f, height);
                reflectionGraphics.ScaleTransform(1.0f, -1.0f);
                Gdiplus::ImageAttributes reflectionAttributes;
                Gdiplus::ColorMatrix reflectionMatrix{};
                reflectionMatrix.m[0][0] = 1.0f;
                reflectionMatrix.m[1][1] = 1.0f;
                reflectionMatrix.m[2][2] = 1.0f;
                reflectionMatrix.m[3][3] = static_cast<REAL>(
                    std::clamp(config.reflectionOpacityPercent / 100.0, 0.0,
                               1.0));
                reflectionMatrix.m[4][4] = 1.0f;
                reflectionAttributes.SetColorMatrix(&reflectionMatrix);
                reflectionGraphics.DrawImage(
                    &foreground,
                    RectF(0.0f, 0.0f, width, height),
                    0.0f, 0.0f, static_cast<REAL>(foreground.GetWidth()),
                    static_cast<REAL>(foreground.GetHeight()),
                    Gdiplus::UnitPixel, &reflectionAttributes);
                reflectionGraphics.Flush();
            }
            std::unique_ptr<Bitmap> reflection(mirrored->Clone(
                0, 0, reflectionWidth, reflectionPixels, PixelFormat32bppPARGB));
            if (reflection) {
                if (config.reflectionBlurPercent > 0.1) {
                    const float reflectionBlur = static_cast<float>(
                        config.reflectionBlurPercent / 100.0 *
                        std::max(2.0, std::min(reflectionWidth,
                                              reflectionPixels) /
                                          9.0));
                    BlurBitmap(*reflection, reflectionBlur);
                }
                ApplyVerticalFade(*reflection, 0.46f, 1.35f);
                graphics.DrawImage(reflection.get(), destination.X,
                                   destination.Y + height + 2.0f, width,
                                   static_cast<REAL>(reflectionPixels));
            }
        }
    }

    Gdiplus::GraphicsPath clipPath;
    AddRoundedRectangle(clipPath, destination, radius);
    graphics.SetClip(&clipPath);
    Gdiplus::ImageAttributes attributes;
    Gdiplus::ColorMatrix matrix{};
    matrix.m[0][0] = 1.0f;
    matrix.m[1][1] = 1.0f;
    matrix.m[2][2] = 1.0f;
    matrix.m[3][3] = static_cast<REAL>(
        std::clamp(config.opacityPercent / 100.0, 0.0, 1.0));
    matrix.m[4][4] = 1.0f;
    attributes.SetColorMatrix(&matrix);
    graphics.DrawImage(
        &foreground, destination, 0.0f, 0.0f,
        static_cast<REAL>(foreground.GetWidth()),
        static_cast<REAL>(foreground.GetHeight()), Gdiplus::UnitPixel,
        &attributes);
    graphics.ResetClip();
}

void DrawPlaceholder(Graphics& graphics, int width, int height,
                     std::wstring_view message) {
    const REAL panelWidth = std::min(width * 0.78f, 620.0f);
    const REAL panelHeight = std::min(height * 0.36f, 190.0f);
    const RectF panel((width - panelWidth) / 2.0f, (height - panelHeight) / 2.0f,
                      panelWidth, panelHeight);
    Gdiplus::GraphicsPath path;
    AddRoundedRectangle(path, panel, panelHeight * 0.12f);
    Gdiplus::SolidBrush brush(Color(205, 12, 18, 29));
    graphics.FillPath(&brush, &path);
    Gdiplus::Pen border(Color(85, 255, 255, 255), 1.0f);
    graphics.DrawPath(&border, &path);

    Gdiplus::FontFamily family(L"Microsoft YaHei UI");
    Gdiplus::Font font(&family, std::clamp(height / 28.0f, 17.0f, 34.0f),
                       Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush textBrush(Color(235, 236, 242, 250));
    Gdiplus::StringFormat format;
    format.SetAlignment(Gdiplus::StringAlignmentCenter);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    graphics.DrawString(message.data(), static_cast<INT>(message.size()), &font,
                        panel, &format, &textBrush);
}

int GetEncoderClsid(const wchar_t* mimeType, CLSID& clsid) {
    UINT count = 0;
    UINT bytes = 0;
    Gdiplus::GetImageEncodersSize(&count, &bytes);
    if (bytes == 0) {
        return -1;
    }
    std::vector<BYTE> buffer(bytes);
    auto* encoders =
        reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
    if (Gdiplus::GetImageEncoders(count, bytes, encoders) != Gdiplus::Ok) {
        return -1;
    }
    for (UINT i = 0; i < count; ++i) {
        if (wcscmp(encoders[i].MimeType, mimeType) == 0) {
            clsid = encoders[i].Clsid;
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace

std::unique_ptr<Bitmap> LoadImage(const std::wstring& path, std::wstring& error) {
    if (path.empty() || !std::filesystem::exists(path)) {
        error = L"图片文件不存在：" + path;
        return nullptr;
    }
    Bitmap source(path.c_str(), FALSE);
    if (source.GetLastStatus() != Gdiplus::Ok || source.GetWidth() == 0 ||
        source.GetHeight() == 0) {
        error = L"无法解码图片：" + path;
        return nullptr;
    }
    // Clone into memory so Bing's cache can be atomically replaced while the
    // renderer still holds the previous preview image.
    std::unique_ptr<Bitmap> image(source.Clone(
        0, 0, static_cast<INT>(source.GetWidth()),
        static_cast<INT>(source.GetHeight()), PixelFormat32bppPARGB));
    if (!image || image->GetLastStatus() != Gdiplus::Ok) {
        error = L"无法将图片载入内存：" + path;
        return nullptr;
    }
    return image;
}

bool ImageRenderer::SetForeground(const std::wstring& path, std::wstring& error) {
    if (path == foregroundPath_ && foreground_) {
        return true;
    }
    auto image = LoadImage(path, error);
    if (!image) {
        foreground_.reset();
        foregroundPath_.clear();
        return false;
    }
    foreground_ = std::move(image);
    foregroundPath_ = path;
    return true;
}

void ImageRenderer::ClearForeground() {
    foreground_.reset();
    foregroundPath_.clear();
}

bool ImageRenderer::SetBackground(const std::wstring& path, bool forceReload,
                                  std::wstring& error) {
    if (!forceReload && path == backgroundPath_ && background_) {
        return true;
    }
    auto image = LoadImage(path, error);
    if (!image) {
        background_.reset();
        backgroundPath_.clear();
        return false;
    }
    background_ = std::move(image);
    backgroundPath_ = path;
    return true;
}

void ImageRenderer::ClearBackground() {
    background_.reset();
    backgroundPath_.clear();
}

std::unique_ptr<Bitmap> ImageRenderer::Render(const AppConfig& config, int width,
                                              int height,
                                              bool showPlaceholder) const {
    width = std::max(64, width);
    height = std::max(64, height);
    auto canvas =
        std::make_unique<Bitmap>(width, height, PixelFormat32bppPARGB);
    if (canvas->GetLastStatus() != Gdiplus::Ok) {
        return nullptr;
    }
    Graphics graphics(canvas.get());
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    graphics.SetCompositingQuality(
        Gdiplus::CompositingQualityHighQuality);

    const Color color = RgbColor(config.backgroundColor);
    Gdiplus::SolidBrush solid(color);
    graphics.FillRectangle(&solid, 0, 0, width, height);

    if (config.backgroundMode != BackgroundMode::Solid && background_) {
        auto backgroundLayer =
            std::make_unique<Bitmap>(width, height, PixelFormat32bppPARGB);
        {
            Graphics backgroundGraphics(backgroundLayer.get());
            backgroundGraphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            backgroundGraphics.SetInterpolationMode(
                Gdiplus::InterpolationModeHighQualityBicubic);
            backgroundGraphics.SetPixelOffsetMode(
                Gdiplus::PixelOffsetModeHighQuality);
            DrawCover(backgroundGraphics, *background_, width, height);
            backgroundGraphics.Flush();
        }
        if (config.backgroundBlurPercent > 0.1) {
            const float radius = static_cast<float>(
                config.backgroundBlurPercent / 100.0 *
                std::max(2.0, std::min(width, height) / 38.0));
            BlurBitmap(*backgroundLayer, radius);
        }
        graphics.DrawImage(backgroundLayer.get(), 0, 0);
    }

    if (foreground_) {
        DrawForeground(graphics, *foreground_, config, width, height);
    } else if (showPlaceholder) {
        DrawPlaceholder(graphics, width, height,
                        L"未找到匹配图片\n请选择文件夹并设置目标日期");
    }
    graphics.Flush();
    return canvas;
}

bool SavePng(Bitmap& bitmap, const std::wstring& path, std::wstring& error) {
    CLSID encoder{};
    if (GetEncoderClsid(L"image/png", encoder) < 0) {
        error = L"系统中没有可用的 PNG 编码器";
        return false;
    }
    const auto temporary = path + L".tmp";
    std::error_code ignore;
    std::filesystem::remove(temporary, ignore);
    if (bitmap.Save(temporary.c_str(), &encoder, nullptr) != Gdiplus::Ok) {
        error = L"生成 PNG 壁纸失败";
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = L"替换壁纸文件失败，Win32 错误：" +
                std::to_wstring(GetLastError());
        return false;
    }
    return true;
}

bool SaveBmp(Bitmap& bitmap, const std::wstring& path, std::wstring& error) {
    CLSID encoder{};
    if (GetEncoderClsid(L"image/bmp", encoder) < 0) {
        error = L"系统中没有可用的 BMP 编码器";
        return false;
    }

    Bitmap compatible(
        static_cast<INT>(bitmap.GetWidth()),
        static_cast<INT>(bitmap.GetHeight()), PixelFormat24bppRGB);
    if (compatible.GetLastStatus() != Gdiplus::Ok) {
        error = L"无法创建 BMP 壁纸画布";
        return false;
    }
    {
        Graphics graphics(&compatible);
        graphics.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        graphics.SetInterpolationMode(
            Gdiplus::InterpolationModeHighQualityBicubic);
        graphics.DrawImage(&bitmap, 0, 0, compatible.GetWidth(),
                           compatible.GetHeight());
        graphics.Flush();
    }

    const auto temporary = path + L".tmp";
    std::error_code ignore;
    std::filesystem::remove(temporary, ignore);
    if (compatible.Save(temporary.c_str(), &encoder, nullptr) !=
        Gdiplus::Ok) {
        error = L"生成 BMP 壁纸失败";
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = L"替换 BMP 壁纸文件失败，Win32 错误：" +
                std::to_wstring(GetLastError());
        return false;
    }
    return true;
}

bool ApplyDesktopWallpaper(const std::wstring& path, std::wstring& error) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        const wchar_t style[] = L"10";
        const wchar_t tile[] = L"0";
        RegSetValueExW(key, L"WallpaperStyle", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(style),
                       static_cast<DWORD>(sizeof(style)));
        RegSetValueExW(key, L"TileWallpaper", 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(tile),
                       static_cast<DWORD>(sizeof(tile)));
    }
    const BOOL updated = SystemParametersInfoW(
        SPI_SETDESKWALLPAPER, 0, const_cast<wchar_t*>(path.c_str()),
        SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    const DWORD win32Error = updated ? ERROR_SUCCESS : GetLastError();
    if (!updated) {
        bool registryMatches = false;
        if (key) {
            RegSetValueExW(
                key, L"Wallpaper", 0, REG_SZ,
                reinterpret_cast<const BYTE*>(path.c_str()),
                static_cast<DWORD>((path.size() + 1) * sizeof(wchar_t)));
            std::wstring currentPath(32768, L'\0');
            DWORD type = REG_SZ;
            DWORD bytes = static_cast<DWORD>(
                currentPath.size() * sizeof(wchar_t));
            if (RegQueryValueExW(
                    key, L"Wallpaper", nullptr, &type,
                    reinterpret_cast<BYTE*>(currentPath.data()), &bytes) ==
                ERROR_SUCCESS) {
                currentPath.resize((bytes / sizeof(wchar_t)) -
                                   (bytes >= sizeof(wchar_t) ? 1 : 0));
                registryMatches =
                    _wcsicmp(currentPath.c_str(), path.c_str()) == 0;
            }
        }
        if (!registryMatches) {
            if (key) {
                RegCloseKey(key);
            }
            error = L"系统拒绝更新壁纸，Win32 错误：" +
                    std::to_wstring(win32Error);
            return false;
        }
        DWORD_PTR ignored = 0;
        SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, 0,
                            SMTO_ABORTIFHUNG, 5000, &ignored);
    }
    if (key) {
        RegCloseKey(key);
    }
    return true;
}

void PrimaryScreenSize(int& width, int& height) {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) {
        width = static_cast<int>(mode.dmPelsWidth);
        height = static_cast<int>(mode.dmPelsHeight);
        return;
    }
    width = GetSystemMetrics(SM_CXSCREEN);
    height = GetSystemMetrics(SM_CYSCREEN);
}

} // namespace wc
