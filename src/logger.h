#pragma once

#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>

namespace wc {

class Logger {
public:
    static Logger& Instance();

    bool Initialize(const std::filesystem::path& filePath);
    void Info(std::wstring_view message);
    void Error(std::wstring_view message);
    void Exception(std::wstring_view context);

private:
    Logger() = default;
    void Write(std::wstring_view level, std::wstring_view message);

    std::mutex mutex_;
    std::ofstream stream_;
    std::filesystem::path path_;
};

} // namespace wc
