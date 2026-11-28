#include "util.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <format>

namespace wc {
namespace {

std::int64_t DaysFromCivil(int year, unsigned month, unsigned day) {
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yearOfEra = static_cast<unsigned>(year - era * 400);
    const unsigned dayOfYear =
        (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const unsigned dayOfEra =
        yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return static_cast<std::int64_t>(era) * 146097 + dayOfEra - 719468;
}

std::wstring LocalDateIsoFromFileTime(std::int64_t fileTime) {
    ULARGE_INTEGER value{};
    value.QuadPart = static_cast<ULONGLONG>(fileTime);
    FILETIME ft{value.LowPart, value.HighPart};
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) ||
        !FileTimeToSystemTime(&localFt, &st)) {
        return {};
    }
    return FormatIsoDate(st.wYear, st.wMonth, st.wDay);
}

} // namespace

std::string WideToUtf8(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                                         text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                        static_cast<int>(text.size()), result.data(), size,
                        nullptr, nullptr);
    return result;
}

std::wstring Utf8ToWide(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                         text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                        static_cast<int>(text.size()), result.data(), size);
    return result;
}

std::wstring ExeDirectory() {
    std::wstring buffer(32768, L'\0');
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return std::filesystem::current_path().wstring();
    }
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path().wstring();
}

std::wstring JoinPath(std::wstring_view directory, std::wstring_view name) {
    if (directory.empty()) {
        return std::wstring(name);
    }
    return (std::filesystem::path(directory) / name).wstring();
}

std::wstring LocalTimeStamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}",
                       st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                       st.wSecond, st.wMilliseconds);
}

std::wstring CurrentDateIso() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return FormatIsoDate(st.wYear, st.wMonth, st.wDay);
}

std::wstring FormatIsoDate(int year, int month, int day) {
    return std::format(L"{:04}-{:02}-{:02}", year, month, day);
}

bool ParseIsoDate(std::wstring_view text, int& year, int& month, int& day) {
    if (text.size() != 10 || text[4] != L'-' || text[7] != L'-') {
        return false;
    }
    auto readTwo = [&](std::size_t offset) -> int {
        if (offset + 1 >= text.size() || !iswdigit(text[offset]) ||
            !iswdigit(text[offset + 1])) {
            return -1;
        }
        return (text[offset] - L'0') * 10 + (text[offset + 1] - L'0');
    };
    if (text[0] < L'1' || text[0] > L'9' || text[1] < L'0' || text[1] > L'9' ||
        text[2] < L'0' || text[2] > L'9' || text[3] < L'0' || text[3] > L'9') {
        return false;
    }
    const int y = (text[0] - L'0') * 1000 + (text[1] - L'0') * 100 +
                  (text[2] - L'0') * 10 + (text[3] - L'0');
    const int m = readTwo(5);
    const int d = readTwo(8);
    if (y < 1900 || y > 9999 || m < 1 || m > 12 || d < 1 || d > 31) {
        return false;
    }
    year = y;
    month = m;
    day = d;
    return true;
}

int DateDifferenceDays(int fromYear, int fromMonth, int fromDay,
                       int toYear, int toMonth, int toDay) {
    const auto from = DaysFromCivil(fromYear, static_cast<unsigned>(fromMonth),
                                    static_cast<unsigned>(fromDay));
    const auto to = DaysFromCivil(toYear, static_cast<unsigned>(toMonth),
                                  static_cast<unsigned>(toDay));
    return static_cast<int>(to - from);
}

int DaysUntilIsoDate(std::wstring_view targetIso) {
    int targetYear = 0;
    int targetMonth = 0;
    int targetDay = 0;
    if (!ParseIsoDate(targetIso, targetYear, targetMonth, targetDay)) {
        return 0;
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return DateDifferenceDays(now.wYear, now.wMonth, now.wDay,
                              targetYear, targetMonth, targetDay);
}

bool IsImageExtension(std::wstring_view extension) {
    const auto ext = UpperAscii(extension);
    return ext == L".JPG" || ext == L".JPEG" || ext == L".PNG" ||
           ext == L".BMP" || ext == L".GIF" || ext == L".TIF" ||
           ext == L".TIFF" || ext == L".WEBP";
}

std::wstring FileNameOnly(std::wstring_view path) {
    return std::filesystem::path(path).filename().wstring();
}

std::wstring UpperAscii(std::wstring_view text) {
    std::wstring result(text);
    std::transform(result.begin(), result.end(), result.begin(), [](wchar_t ch) {
        if (ch >= L'a' && ch <= L'z') {
            return static_cast<wchar_t>(ch - L'a' + L'A');
        }
        return ch;
    });
    return result;
}

std::wstring FormatPercent(double value) {
    if (std::abs(value - std::round(value)) < 0.01) {
        return std::format(L"{:.0f}%", value);
    }
    return std::format(L"{:.1f}%", value);
}

bool EnsureDirectory(const std::wstring& path) {
    std::error_code error;
    if (std::filesystem::exists(path, error)) {
        return std::filesystem::is_directory(path, error);
    }
    return std::filesystem::create_directories(path, error);
}

bool SameLocalDay(std::int64_t fileTime, const std::wstring& localDateIso) {
    return !localDateIso.empty() && LocalDateIsoFromFileTime(fileTime) == localDateIso;
}

} // namespace wc
