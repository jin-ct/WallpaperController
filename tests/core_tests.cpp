#include "config.h"
#include "date_matcher.h"
#include "image_engine.h"
#include "logger.h"
#include "storage.h"
#include "util.h"

#include <Windows.h>
#include <gdiplus.h>
#include <objidl.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

int failures = 0;

void Check(bool condition, std::string_view message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

void TouchFile(const std::filesystem::path& path) {
    std::ofstream stream(path, std::ios::binary);
    stream << "test";
}

void TestDateMatching(const std::filesystem::path& root) {
    const auto arabic = root / L"arabic";
    const auto chinese = root / L"chinese";
    std::filesystem::create_directories(arabic);
    std::filesystem::create_directories(chinese);
    TouchFile(arabic / L"23.jpg");
    TouchFile(arabic / L"foo24.jpg");
    TouchFile(chinese / L"倒计时二十三天.png");

    const auto arabicMatch = wc::FindImageForCountdown(arabic.wstring(), 23);
    Check(arabicMatch.found, "Arabic countdown filename should match");
    Check(wc::FileNameOnly(arabicMatch.path) == L"23.jpg",
          "Arabic matcher should choose the exact 23 token");

    const auto chineseMatch = wc::FindImageForCountdown(chinese.wstring(), 23);
    Check(chineseMatch.found, "Chinese countdown filename should match");
    Check(wc::FileNameOnly(chineseMatch.path) == L"倒计时二十三天.png",
          "Chinese matcher should choose the exact Chinese token");

    Check(wc::ParseChineseNumber(L"二十三") == 23, "Chinese 23 parse");
    Check(wc::ParseChineseNumber(L"二百零五") == 205, "Chinese 205 parse");
    Check(wc::ParseChineseNumber(L"一千零二") == 1002, "Chinese 1002 parse");
    Check(wc::ParseChineseNumber(L"二〇二六") == 2026,
          "Positional Chinese digits parse");
    const auto numbers = wc::ExtractCountdownNumbers(L"2026-12-31_23天.jpg");
    Check(std::find(numbers.begin(), numbers.end(), 23) != numbers.end(),
          "Filename extraction should retain countdown 23");
}

void TestConfig(const std::filesystem::path& root) {
    wc::AppConfig original;
    original.imageFolder = L"D:\\壁纸\\倒计时";
    original.targetDate = L"2027-01-15";
    original.scalePercent = 123;
    original.offsetXPercent = -17;
    original.offsetYPercent = 9;
    original.opacityPercent = 84;
    original.shadowPercent = 42;
    original.shadowColor = 0xC24B32;
    original.cornerPercent = 11;
    original.reflection = false;
    original.reflectionOpacityPercent = 67;
    original.reflectionBlurPercent = 23;
    original.backgroundMode = wc::BackgroundMode::CustomImage;
    original.customBackgroundPath = L"D:\\图片\\背景 01.png";
    original.backgroundBlurPercent = 38;
    original.bingDailyRefresh = false;
    original.autoStart = true;
    original.windowWidth = 1111;
    original.windowHeight = 777;

    const auto path = (root / L"config.json").wstring();
    std::wstring error;
    Check(wc::SaveConfig(original, path, error), "Config should save");
    const auto loaded = wc::LoadConfig(path);
    Check(loaded.imageFolder == original.imageFolder, "Config image folder round-trip");
    Check(loaded.targetDate == original.targetDate, "Config target date round-trip");
    Check(loaded.scalePercent == original.scalePercent, "Config scale round-trip");
    Check(loaded.backgroundMode == original.backgroundMode,
          "Config background mode round-trip");
    Check(loaded.customBackgroundPath == original.customBackgroundPath,
          "Config Unicode background path round-trip");
    Check(!loaded.reflection && !loaded.bingDailyRefresh,
          "Config booleans round-trip");
    Check(loaded.shadowColor == original.shadowColor,
          "Config shadow color round-trip");
    Check(loaded.reflectionOpacityPercent ==
              original.reflectionOpacityPercent,
          "Config reflection opacity round-trip");
    Check(loaded.reflectionBlurPercent == original.reflectionBlurPercent,
          "Config reflection blur round-trip");
    Check(loaded.windowWidth == original.windowWidth &&
              loaded.windowHeight == original.windowHeight,
          "Window size should persist");

    const auto fresh = wc::LoadConfig((root / L"missing-config.json").wstring());
    Check(fresh.windowHeight == 700,
          "First launch should use the minimum window height");
}

void TestRendering(const std::filesystem::path& root) {
    using namespace Gdiplus;
    const auto backgroundPath = root / L"background.png";
    const auto foregroundPath = root / L"foreground.png";
    const auto outputPath = root / L"composed.png";
    const auto bitmapOutputPath = root / L"composed.bmp";
    const auto reflectionPath = root / L"reflection.png";

    Bitmap background(1600, 900, PixelFormat32bppARGB);
    {
        Graphics graphics(&background);
        LinearGradientBrush gradient(
            Point(0, 0), Point(1600, 900), Color(255, 17, 51, 89),
            Color(255, 16, 137, 128));
        graphics.FillRectangle(&gradient, 0, 0, 1600, 900);
    }

    Bitmap foreground(800, 500, PixelFormat32bppARGB);
    {
        Graphics graphics(&foreground);
        SolidBrush brush(Color(255, 237, 178, 74));
        graphics.FillRectangle(&brush, 0, 0, 800, 500);
        SolidBrush accent(Color(255, 34, 65, 112));
        graphics.FillEllipse(&accent, 210, 90, 380, 320);
    }

    std::wstring error;
    Check(wc::SavePng(background, backgroundPath.wstring(), error),
          "Test background PNG should save");
    Check(wc::SavePng(foreground, foregroundPath.wstring(), error),
          "Test foreground PNG should save");

    wc::ImageRenderer renderer;
    Check(renderer.SetForeground(foregroundPath.wstring(), error),
          "Renderer foreground load");
    Check(renderer.SetBackground(backgroundPath.wstring(), true, error),
          "Renderer background load");

    wc::AppConfig config;
    config.backgroundMode = wc::BackgroundMode::CustomImage;
    config.customBackgroundPath = backgroundPath.wstring();
    config.backgroundBlurPercent = 48;
    config.scalePercent = 112;
    config.offsetXPercent = 7;
    config.offsetYPercent = -4;
    config.opacityPercent = 91;
    config.shadowPercent = 45;
    config.cornerPercent = 12;
    config.reflection = true;

    auto result = renderer.Render(config, 960, 540, true);
    Check(result != nullptr, "Image renderer should return a bitmap");
    if (result) {
        Check(result->GetWidth() == 960 && result->GetHeight() == 540,
              "Rendered bitmap dimensions");
        Color center{};
        Check(result->GetPixel(480, 270, &center) == Ok,
              "Rendered bitmap pixel access");
        Check((center.GetR() + center.GetG() + center.GetB()) > 30,
              "Rendered bitmap should not be blank");
        Check(wc::SavePng(*result, outputPath.wstring(), error),
              "Composed preview PNG should save");
        Check(wc::SaveBmp(*result, bitmapOutputPath.wstring(), error),
              "Windows 7 wallpaper BMP should save");
        std::ifstream bitmapStream(bitmapOutputPath, std::ios::binary);
        char bitmapSignature[2]{};
        bitmapStream.read(bitmapSignature, 2);
        Check(bitmapSignature[0] == 'B' && bitmapSignature[1] == 'M',
              "Wallpaper output should be a valid BMP file");
    }

    renderer.ClearForeground();
    config.backgroundBlurPercent = 100;
    auto blurredBackground = renderer.Render(config, 320, 180, false);
    Check(blurredBackground != nullptr, "Blurred background render");
    if (blurredBackground) {
        int maximumDelta = 0;
        for (int x = 10; x < 300; ++x) {
            Gdiplus::Color left{};
            Gdiplus::Color right{};
            blurredBackground->GetPixel(x, 20, &left);
            blurredBackground->GetPixel(x + 1, 20, &right);
            maximumDelta = std::max(
                maximumDelta,
                std::abs(static_cast<int>(left.GetR()) - right.GetR()) +
                    std::abs(static_cast<int>(left.GetG()) - right.GetG()) +
                    std::abs(static_cast<int>(left.GetB()) - right.GetB()));
        }
        Check(maximumDelta < 30,
              "Blurred background must not contain channel wrap noise");
    }

    Check(renderer.SetForeground(foregroundPath.wstring(), error),
          "Renderer foreground reload for reflection");
    config.backgroundMode = wc::BackgroundMode::Solid;
    config.backgroundBlurPercent = 0;
    config.backgroundColor = 0x05070A;
    config.scalePercent = 50;
    config.offsetXPercent = 0;
    config.offsetYPercent = 0;
    config.opacityPercent = 100;
    config.shadowPercent = 0;
    config.cornerPercent = 12;
    config.reflection = true;
    config.reflectionOpacityPercent = 100;
    config.reflectionBlurPercent = 15;
    auto reflected = renderer.Render(config, 400, 300, false);
    Check(reflected != nullptr, "Reflection render");
    if (reflected) {
        auto rowBrightness = [&](int y) {
            int total = 0;
            for (int x = 110; x < 290; ++x) {
                Gdiplus::Color pixel{};
                reflected->GetPixel(x, y, &pixel);
                total += pixel.GetR() + pixel.GetG() + pixel.GetB();
            }
            return total;
        };
        Check(rowBrightness(220) > rowBrightness(275) * 3,
              "Reflection should fade downward");
        Gdiplus::Color roundedCorner{};
        Gdiplus::Color reflectionCenter{};
        reflected->GetPixel(102, 218, &roundedCorner);
        reflected->GetPixel(200, 218, &reflectionCenter);
        Check(roundedCorner.GetR() + roundedCorner.GetG() +
                      roundedCorner.GetB() <
                  (reflectionCenter.GetR() + reflectionCenter.GetG() +
                   reflectionCenter.GetB()) /
                      3,
              "Reflection should preserve rounded corners");
        Check(wc::SavePng(*reflected, reflectionPath.wstring(), error),
              "Reflection preview PNG should save");
    }

    config.reflection = false;
    config.shadowPercent = 100;
    config.shadowColor = 0xE04030;
    auto coloredShadow = renderer.Render(config, 400, 300, false);
    Check(coloredShadow != nullptr, "Colored shadow render");
    if (coloredShadow) {
        Gdiplus::Color shadowPixel{};
        coloredShadow->GetPixel(200, 224, &shadowPixel);
        Check(shadowPixel.GetR() >
                  shadowPixel.GetG() + 8 &&
                  shadowPixel.GetR() > shadowPixel.GetB() + 8,
              "Shadow color and 100% strength should be visible");
    }
}

void TestStorageLayout(const std::filesystem::path& root) {
    const auto applicationRoot = root / L"storage";
    std::filesystem::create_directories(applicationRoot);
    TouchFile(applicationRoot / L"config.json");
    TouchFile(applicationRoot / L"wallpaper_controller.log");
    TouchFile(applicationRoot / L"bing_cache_old.jpg");
    TouchFile(applicationRoot / L"wallpaper_output.png");
    TouchFile(applicationRoot / L"bing_cache_orphan.jpg.tmp");

    wc::DataLayout layout;
    std::wstring error;
    Check(wc::PrepareDataLayout(applicationRoot, layout, error),
          "Data folders should be created and legacy files migrated");
    Check(std::filesystem::is_directory(layout.configDirectory) &&
              std::filesystem::is_directory(layout.logsDirectory) &&
              std::filesystem::is_directory(layout.cacheDirectory),
          "Config, log and cache folders should exist");
    Check(std::filesystem::exists(layout.configFile),
          "Legacy config should move into config folder");
    Check(std::filesystem::exists(layout.logFile),
          "Legacy log should move into logs folder");
    Check(std::filesystem::exists(layout.cacheDirectory / L"bing_cache_old.jpg"),
          "Legacy Bing cache should move into cache folder");
    Check(!std::filesystem::exists(applicationRoot /
                                   L"bing_cache_orphan.jpg.tmp"),
          "Legacy temporary files should be removed");

    const auto olderBing = layout.cacheDirectory / L"bing_cache_old.jpg";
    const auto newerBing = layout.cacheDirectory / L"bing_cache_new.jpg";
    TouchFile(newerBing);
    std::filesystem::last_write_time(
        olderBing,
        std::filesystem::file_time_type::clock::now() - std::chrono::seconds(20));
    std::filesystem::last_write_time(
        newerBing,
        std::filesystem::file_time_type::clock::now());

    const auto obsoleteWallpaper =
        layout.cacheDirectory / L"wallpaper_output_old.png";
    const auto latestWallpaper =
        layout.cacheDirectory / L"wallpaper_output_new.bmp";
    TouchFile(obsoleteWallpaper);
    TouchFile(latestWallpaper);
    std::filesystem::last_write_time(
        obsoleteWallpaper,
        std::filesystem::file_time_type::clock::now() -
            std::chrono::seconds(20));
    std::filesystem::last_write_time(
        latestWallpaper,
        std::filesystem::file_time_type::clock::now());
    TouchFile(layout.cacheDirectory / L"download.jpg.tmp");

    Check(wc::FindLatestBingCache(layout.cacheDirectory) ==
              newerBing.wstring(),
          "Latest Bing cache should be selected");
    wc::CleanupCacheDirectory(layout.cacheDirectory, newerBing);
    Check(!std::filesystem::exists(olderBing),
          "Obsolete Bing cache should be removed");
    Check(std::filesystem::exists(newerBing),
          "Current Bing cache should be retained");
    Check(!std::filesystem::exists(layout.cacheDirectory /
                                   L"download.jpg.tmp"),
          "Temporary cache files should be removed");
    Check(!std::filesystem::exists(obsoleteWallpaper),
          "Older wallpaper output cache should be removed");
    Check(std::filesystem::exists(latestWallpaper),
          "Latest wallpaper output cache should be retained");
}

} // namespace

int wmain() {
    wc::Logger::Instance().Initialize(L"core_tests.log");
    Gdiplus::GdiplusStartupInput input{};
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) {
        std::cerr << "GDI+ startup failed\n";
        return 2;
    }

    const auto root =
        std::filesystem::path(L"core_test_output").lexically_normal();
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root, error);
    TestDateMatching(root);
    TestConfig(root);
    TestRendering(root);
    TestStorageLayout(root);

    Gdiplus::GdiplusShutdown(token);
    if (failures == 0) {
        std::cout << "All core tests passed. Output: "
                  << std::filesystem::absolute(root).string() << '\n';
        return 0;
    }
    std::cerr << failures << " test(s) failed. Output: "
              << std::filesystem::absolute(root).string() << '\n';
    return 1;
}
