#pragma once

#include <optional>
#include <string>
#include <vector>

namespace wc {

struct ImageMatch {
    bool found = false;
    int remainingDays = 0;
    std::wstring path;
    std::wstring error;
};

std::optional<int> ParseChineseNumber(std::wstring_view text);
std::vector<int> ExtractCountdownNumbers(std::wstring_view fileName);
ImageMatch FindImageForCountdown(const std::wstring& folder, int remainingDays);

} // namespace wc
