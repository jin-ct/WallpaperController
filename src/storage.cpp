#include "storage.h"

#include <Windows.h>

#include <algorithm>
#include <system_error>

namespace wc {
namespace {

bool EnsureDirectory(const std::filesystem::path& directory) {
    std::error_code error;
    if (std::filesystem::exists(directory, error)) {
        return !error && std::filesystem::is_directory(directory, error);
    }
    return std::filesystem::create_directories(directory, error) && !error;
}

bool MoveFileIfTargetMissing(const std::filesystem::path& source,
                             const std::filesystem::path& destination) {
    std::error_code error;
    if (!std::filesystem::exists(source, error) || error) {
        return true;
    }
    if (std::filesystem::exists(destination, error) || error) {
        return false;
    }
    std::filesystem::rename(source, destination, error);
    return !error;
}

bool StartsWithBingCache(const std::filesystem::path& path) {
    return path.filename().wstring().starts_with(L"bing_cache");
}

bool StartsWithWallpaperOutput(const std::filesystem::path& path) {
    return path.filename().wstring().starts_with(L"wallpaper_output");
}

void MoveLegacyFiles(const std::filesystem::path& root,
                     const DataLayout& layout) {
    MoveFileIfTargetMissing(root / L"config.json", layout.configFile);
    MoveFileIfTargetMissing(root / L"wallpaper_controller.log",
                            layout.logFile);
    MoveFileIfTargetMissing(root / L"wallpaper_controller.log.old",
                            layout.logsDirectory /
                                L"wallpaper_controller.log.old");

    std::error_code error;
    for (std::filesystem::directory_iterator iterator(root, error), end;
         !error && iterator != end; iterator.increment(error)) {
        if (!iterator->is_regular_file(error) || error) {
            continue;
        }
        const auto path = iterator->path();
        const auto filename = path.filename();
        if (StartsWithBingCache(path)) {
            if (path.extension() == L".tmp") {
                std::filesystem::remove(path, error);
            } else {
                MoveFileIfTargetMissing(path, layout.cacheDirectory / filename);
            }
        } else if (filename == L"wallpaper_output.png" ||
                   filename == L"wallpaper_output.bmp") {
            MoveFileIfTargetMissing(path, layout.cacheDirectory / filename);
        }
    }
}

std::filesystem::path FindLatestWallpaperOutput(
    const std::filesystem::path& cacheDirectory) {
    std::error_code error;
    std::filesystem::path latest;
    std::filesystem::file_time_type latestTime{};
    for (std::filesystem::directory_iterator iterator(cacheDirectory, error),
         end;
         !error && iterator != end; iterator.increment(error)) {
        const auto path = iterator->path();
        const auto extension = path.extension().wstring();
        if (!iterator->is_regular_file(error) || error ||
            !StartsWithWallpaperOutput(path) ||
            (extension != L".png" && extension != L".bmp")) {
            continue;
        }
        const auto modified = iterator->last_write_time(error);
        if (!error && (latest.empty() || modified > latestTime)) {
            latest = path;
            latestTime = modified;
        }
    }
    return latest;
}

} // namespace

bool PrepareDataLayout(const std::filesystem::path& rootDirectory,
                       DataLayout& layout, std::wstring& error) {
    layout = {};
    layout.rootDirectory = rootDirectory;
    layout.configDirectory = rootDirectory / L"config";
    layout.logsDirectory = rootDirectory / L"logs";
    layout.cacheDirectory = rootDirectory / L"cache";
    layout.configFile = layout.configDirectory / L"config.json";
    layout.logFile = layout.logsDirectory / L"wallpaper_controller.log";
    layout.wallpaperOutputFile =
        layout.cacheDirectory / L"wallpaper_output.bmp";

    if (!EnsureDirectory(layout.configDirectory) ||
        !EnsureDirectory(layout.logsDirectory) ||
        !EnsureDirectory(layout.cacheDirectory)) {
        error = L"无法创建 config、logs 或 cache 目录";
        return false;
    }

    MoveLegacyFiles(rootDirectory, layout);
    return true;
}

std::wstring FindLatestBingCache(
    const std::filesystem::path& cacheDirectory) {
    std::error_code error;
    std::filesystem::path latest;
    std::filesystem::file_time_type latestTime{};
    for (std::filesystem::directory_iterator iterator(cacheDirectory, error),
         end;
         !error && iterator != end; iterator.increment(error)) {
        const auto path = iterator->path();
        if (!iterator->is_regular_file(error) || error ||
            !StartsWithBingCache(path) || path.extension() != L".jpg") {
            continue;
        }
        const auto modified = iterator->last_write_time(error);
        if (!error && (latest.empty() || modified > latestTime)) {
            latest = path;
            latestTime = modified;
        }
    }
    return latest.wstring();
}

std::filesystem::path MakeNewWallpaperOutputPath(
    const std::filesystem::path& cacheDirectory) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t filename[128]{};
    swprintf_s(filename,
               L"wallpaper_output_%04u%02u%02u_%02u%02u%02u_%llu.bmp",
               now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
               now.wSecond,
               static_cast<unsigned long long>(GetTickCount64()));
    return cacheDirectory / filename;
}

void CleanupCacheDirectory(const std::filesystem::path& cacheDirectory,
                           const std::filesystem::path& keepBingCache) {
    std::error_code error;
    const auto latestWallpaper = FindLatestWallpaperOutput(cacheDirectory);
    for (std::filesystem::directory_iterator iterator(cacheDirectory, error),
         end;
         !error && iterator != end; iterator.increment(error)) {
        const auto path = iterator->path();
        if (!iterator->is_regular_file(error) || error) {
            continue;
        }
        const auto extension = path.extension().wstring();
        const bool temporary =
            extension == L".tmp" || extension == L".part";
        const bool obsoleteBing =
            StartsWithBingCache(path) && path != keepBingCache;
        const bool obsoleteWallpaper =
            StartsWithWallpaperOutput(path) && path != latestWallpaper;
        if (temporary || obsoleteBing || obsoleteWallpaper) {
            std::filesystem::remove(path, error);
            error.clear();
        }
    }
}

} // namespace wc
