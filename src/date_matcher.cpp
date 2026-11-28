#include "date_matcher.h"

#include "util.h"

#include <algorithm>
#include <filesystem>
#include <limits>
#include <tuple>

namespace wc {
namespace {

bool IsChineseDigit(wchar_t ch) {
    return ch == L'零' || ch == L'〇' || ch == L'一' || ch == L'二' ||
           ch == L'两' || ch == L'三' || ch == L'四' || ch == L'五' ||
           ch == L'六' || ch == L'七' || ch == L'八' || ch == L'九';
}

bool IsChineseUnit(wchar_t ch) {
    return ch == L'十' || ch == L'百' || ch == L'千' || ch == L'万';
}

int ChineseDigitValue(wchar_t ch) {
    switch (ch) {
    case L'零':
    case L'〇':
        return 0;
    case L'一':
        return 1;
    case L'二':
    case L'两':
        return 2;
    case L'三':
        return 3;
    case L'四':
        return 4;
    case L'五':
        return 5;
    case L'六':
        return 6;
    case L'七':
        return 7;
    case L'八':
        return 8;
    case L'九':
        return 9;
    default:
        return -1;
    }
}

bool IsSeparator(wchar_t ch) {
    return ch == L'_' || ch == L'-' || ch == L' ' || ch == L'(' || ch == L')' ||
           ch == L'[' || ch == L']' || ch == L'[' || ch == L'.';
}

int NearbyMarkerScore(std::wstring_view stem, std::size_t begin, std::size_t end) {
    int score = 0;
    const std::size_t afterEnd = std::min(stem.size(), end + 5);
    const auto after = stem.substr(end, afterEnd - end);
    if (after.find(L'天') != std::wstring_view::npos ||
        after.find(L'日') != std::wstring_view::npos) {
        score += 30;
    }
    const std::size_t beforeStart = begin > 8 ? begin - 8 : 0;
    const auto before = stem.substr(beforeStart, begin - beforeStart);
    if (before.find(L'倒') != std::wstring_view::npos ||
        before.find(L'剩') != std::wstring_view::npos ||
        before.find(L"days") != std::wstring_view::npos ||
        before.find(L"Days") != std::wstring_view::npos) {
        score += 25;
    }
    if (begin == 0 || IsSeparator(stem[begin - 1])) {
        score += 8;
    }
    if (end == stem.size() || IsSeparator(stem[end])) {
        score += 8;
    }
    return score;
}

struct Candidate {
    int number = 0;
    int score = 0;
    std::wstring file;
};

} // namespace

std::optional<int> ParseChineseNumber(std::wstring_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    bool hasUnit = false;
    for (const wchar_t ch : text) {
        if (!IsChineseDigit(ch) && !IsChineseUnit(ch)) {
            return std::nullopt;
        }
        hasUnit = hasUnit || IsChineseUnit(ch);
    }

    if (!hasUnit) {
        std::int64_t number = 0;
        for (const wchar_t ch : text) {
            const int digit = ChineseDigitValue(ch);
            if (digit < 0) {
                return std::nullopt;
            }
            number = number * 10 + digit;
            if (number > std::numeric_limits<int>::max()) {
                return std::nullopt;
            }
        }
        return static_cast<int>(number);
    }

    std::int64_t total = 0;
    std::int64_t section = 0;
    int pendingDigit = -1;
    for (const wchar_t ch : text) {
        if (IsChineseDigit(ch)) {
            const int digit = ChineseDigitValue(ch);
            if (digit == 0) {
                if (pendingDigit >= 0) {
                    pendingDigit = -1;
                }
                continue;
            }
            pendingDigit = digit;
            continue;
        }
        const int unit = ch == L'十' ? 10 : ch == L'百' ? 100 : ch == L'千' ? 1000 : 10000;
        const int digit = pendingDigit < 0 ? 1 : pendingDigit;
        if (unit == 10000) {
            section += digit;
            total = (total + section) * 10000;
            section = 0;
        } else {
            section += static_cast<std::int64_t>(digit) * unit;
        }
        pendingDigit = -1;
        if (total + section > std::numeric_limits<int>::max()) {
            return std::nullopt;
        }
    }
    if (pendingDigit >= 0) {
        section += pendingDigit;
    }
    if (total + section > std::numeric_limits<int>::max()) {
        return std::nullopt;
    }
    return static_cast<int>(total + section);
}

std::vector<int> ExtractCountdownNumbers(std::wstring_view fileName) {
    std::vector<int> numbers;
    const std::wstring stem = std::filesystem::path(fileName).stem().wstring();
    std::size_t i = 0;
    while (i < stem.size()) {
        if (stem[i] >= L'0' && stem[i] <= L'9') {
            std::int64_t number = 0;
            while (i < stem.size() && stem[i] >= L'0' && stem[i] <= L'9') {
                number = number * 10 + (stem[i] - L'0');
                if (number > 1000000) {
                    number = 1000001;
                }
                ++i;
            }
            if (number <= 1000000) {
                numbers.push_back(static_cast<int>(number));
            }
            continue;
        }
        if (IsChineseDigit(stem[i])) {
            const std::size_t begin = i;
            while (i < stem.size() && (IsChineseDigit(stem[i]) || IsChineseUnit(stem[i]))) {
                ++i;
            }
            if (const auto number = ParseChineseNumber(stem.substr(begin, i - begin))) {
                numbers.push_back(*number);
            }
            continue;
        }
        ++i;
    }
    return numbers;
}

ImageMatch FindImageForCountdown(const std::wstring& folder, int remainingDays) {
    ImageMatch result;
    result.remainingDays = remainingDays;
    if (folder.empty()) {
        result.error = L"尚未选择图片文件夹";
        return result;
    }
    std::error_code error;
    if (!std::filesystem::is_directory(folder, error)) {
        result.error = L"图片文件夹不存在或无法访问";
        return result;
    }

    std::vector<Candidate> matches;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
        if (!it->is_regular_file(error) || !IsImageExtension(it->path().extension().wstring())) {
            continue;
        }
        const std::wstring filename = it->path().filename().wstring();
        const std::wstring stem = it->path().stem().wstring();
        std::size_t searchFrom = 0;
        bool isMatch = false;
        int bestScore = -1;

        // Score matching tokens directly so a filename such as
        // "2026-12-31_倒计时23天.jpg" favors 23 over unrelated date fields.
        searchFrom = 0;
        while (searchFrom < stem.size()) {
            if (stem[searchFrom] >= L'0' && stem[searchFrom] <= L'9') {
                const std::size_t begin = searchFrom;
                std::int64_t number = 0;
                while (searchFrom < stem.size() && stem[searchFrom] >= L'0' &&
                       stem[searchFrom] <= L'9') {
                    number = number * 10 + (stem[searchFrom] - L'0');
                    ++searchFrom;
                }
                if (number == remainingDays) {
                    isMatch = true;
                    bestScore = std::max(bestScore, NearbyMarkerScore(stem, begin, searchFrom));
                }
                continue;
            }
            if (IsChineseDigit(stem[searchFrom])) {
                const std::size_t begin = searchFrom;
                while (searchFrom < stem.size() &&
                       (IsChineseDigit(stem[searchFrom]) || IsChineseUnit(stem[searchFrom]))) {
                    ++searchFrom;
                }
                if (ParseChineseNumber(stem.substr(begin, searchFrom - begin)) ==
                    remainingDays) {
                    isMatch = true;
                    bestScore = std::max(bestScore, NearbyMarkerScore(stem, begin, searchFrom));
                }
                continue;
            }
            ++searchFrom;
        }
        if (isMatch) {
            matches.push_back({remainingDays, bestScore, filename});
        }
    }

    if (error) {
        result.error = L"读取图片文件夹失败";
        return result;
    }
    if (matches.empty()) {
        result.error = L"没有找到倒计时为 " + std::to_wstring(remainingDays) +
                       L" 天的图片（支持阿拉伯数字和汉字数字）";
        return result;
    }
    std::sort(matches.begin(), matches.end(), [](const Candidate& left, const Candidate& right) {
        return std::tie(left.score, left.file) > std::tie(right.score, right.file);
    });
    result.found = true;
    result.path = std::filesystem::path(folder).append(matches.front().file).wstring();
    return result;
}

} // namespace wc
