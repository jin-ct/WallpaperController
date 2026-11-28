#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace wc {

std::string WideToUtf8(std::wstring_view text);
std::wstring Utf8ToWide(std::string_view text);
std::wstring ExeDirectory();
std::wstring JoinPath(std::wstring_view directory, std::wstring_view name);
std::wstring LocalTimeStamp();
std::wstring CurrentDateIso();
std::wstring FormatIsoDate(int year, int month, int day);
bool ParseIsoDate(std::wstring_view text, int& year, int& month, int& day);
int DateDifferenceDays(int fromYear, int fromMonth, int fromDay,
                       int toYear, int toMonth, int toDay);
int DaysUntilIsoDate(std::wstring_view targetIso);
bool IsImageExtension(std::wstring_view extension);
std::wstring FileNameOnly(std::wstring_view path);
std::wstring UpperAscii(std::wstring_view text);
std::wstring FormatPercent(double value);
bool EnsureDirectory(const std::wstring& path);
bool SameLocalDay(std::int64_t fileTime, const std::wstring& localDateIso);

} // namespace wc
