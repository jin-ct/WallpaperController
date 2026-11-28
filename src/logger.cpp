#include "logger.h"

#include "util.h"

#include <Windows.h>

namespace wc {

Logger& Logger::Instance() {
    static Logger logger;
    return logger;
}

bool Logger::Initialize(const std::filesystem::path& filePath) {
    std::scoped_lock lock(mutex_);
    path_ = filePath;
    std::error_code error;
    if (std::filesystem::exists(path_, error) &&
        std::filesystem::file_size(path_, error) > 2 * 1024 * 1024) {
        auto backup = path_;
        backup += L".old";
        MoveFileExW(path_.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    const bool newFile =
        !std::filesystem::exists(path_, error) ||
        std::filesystem::file_size(path_, error) == 0;
    stream_.open(path_, std::ios::out | std::ios::app | std::ios::binary);
    if (stream_.is_open() && newFile) {
        constexpr unsigned char bom[] = {0xEF, 0xBB, 0xBF};
        stream_.write(reinterpret_cast<const char*>(bom), sizeof(bom));
        stream_.flush();
    }
    return stream_.is_open();
}

void Logger::Info(std::wstring_view message) {
    Write(L"INFO", message);
}

void Logger::Error(std::wstring_view message) {
    Write(L"ERROR", message);
}

void Logger::Exception(std::wstring_view context) {
    const DWORD code = GetLastError();
    Write(L"ERROR", std::wstring(context) + L" (Win32=" + std::to_wstring(code) + L")");
}

void Logger::Write(std::wstring_view level, std::wstring_view message) {
    std::scoped_lock lock(mutex_);
    if (!stream_.is_open()) {
        return;
    }
    const auto line = L"[" + LocalTimeStamp() + L"] [" + std::wstring(level) +
                      L"] " + std::wstring(message) + L"\r\n";
    const auto utf8 = WideToUtf8(line);
    stream_.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
    stream_.flush();
}

} // namespace wc
