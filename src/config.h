#pragma once

#include <cstdint>
#include <limits>
#include <string>

namespace wc {

enum class BackgroundMode : int {
    Solid = 0,
    Bing = 1,
    CustomImage = 2,
};

struct AppConfig {
    std::wstring imageFolder;
    std::wstring targetDate;

    double scalePercent = 100.0;
    double offsetXPercent = 0.0;
    double offsetYPercent = 0.0;
    double opacityPercent = 100.0;
    double shadowPercent = 35.0;
    std::uint32_t shadowColor = 0x000000;
    double cornerPercent = 8.0;
    bool reflection = true;
    double reflectionOpacityPercent = 55.0;
    double reflectionBlurPercent = 10.0;

    BackgroundMode backgroundMode = BackgroundMode::Solid;
    std::uint32_t backgroundColor = 0x182333;
    std::wstring customBackgroundPath;
    double backgroundBlurPercent = 25.0;
    bool bingDailyRefresh = true;

    bool autoStart = false;
    bool applyOnStart = true;

    int windowX = std::numeric_limits<int>::min();
    int windowY = std::numeric_limits<int>::min();
    int windowWidth = 1280;
    int windowHeight = 700;
};

AppConfig LoadConfig(const std::wstring& path);
bool SaveConfig(const AppConfig& config, const std::wstring& path,
                std::wstring& error);

} // namespace wc
