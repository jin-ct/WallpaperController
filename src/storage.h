#pragma once

#include <filesystem>
#include <string>

namespace wc {

struct DataLayout {
    std::filesystem::path rootDirectory;
    std::filesystem::path configDirectory;
    std::filesystem::path logsDirectory;
    std::filesystem::path cacheDirectory;
    std::filesystem::path configFile;
    std::filesystem::path logFile;
    std::filesystem::path wallpaperOutputFile;
};

bool PrepareDataLayout(const std::filesystem::path& rootDirectory,
                       DataLayout& layout, std::wstring& error);
std::wstring FindLatestBingCache(
    const std::filesystem::path& cacheDirectory);
std::filesystem::path MakeNewWallpaperOutputPath(
    const std::filesystem::path& cacheDirectory);
void CleanupCacheDirectory(const std::filesystem::path& cacheDirectory,
                           const std::filesystem::path& keepBingCache);

} // namespace wc
