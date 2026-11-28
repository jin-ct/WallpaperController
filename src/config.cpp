#include "config.h"

#include "logger.h"
#include "util.h"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <variant>
#include <vector>

namespace wc {
namespace {

struct JsonValue {
    using Object = std::map<std::string, JsonValue>;
    using Array = std::vector<JsonValue>;
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> value;

    const JsonValue* Find(std::string_view key) const {
        const auto* object = std::get_if<Object>(&value);
        if (!object) {
            return nullptr;
        }
        const auto it = object->find(std::string(key));
        return it == object->end() ? nullptr : &it->second;
    }

    std::string StringOr(std::string fallback) const {
        const auto* text = std::get_if<std::string>(&value);
        return text ? *text : std::move(fallback);
    }

    double NumberOr(double fallback) const {
        const auto* number = std::get_if<double>(&value);
        return number ? *number : fallback;
    }

    bool BoolOr(bool fallback) const {
        const auto* boolean = std::get_if<bool>(&value);
        return boolean ? *boolean : fallback;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view text) : text_(text) {}

    bool Parse(JsonValue& result, std::string& error) {
        SkipWhitespace();
        if (!ParseValue(result)) {
            error = error_ + " at byte " + std::to_string(position_);
            return false;
        }
        SkipWhitespace();
        if (position_ != text_.size()) {
            error = "Unexpected trailing JSON data";
            return false;
        }
        return true;
    }

private:
    void SkipWhitespace() {
        while (position_ < text_.size()) {
            const char ch = text_[position_];
            if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
                break;
            }
            ++position_;
        }
    }

    bool Consume(char expected) {
        if (position_ >= text_.size() || text_[position_] != expected) {
            return false;
        }
        ++position_;
        return true;
    }

    bool ParseValue(JsonValue& value) {
        SkipWhitespace();
        if (position_ >= text_.size()) {
            return Fail("Unexpected end of JSON");
        }
        switch (text_[position_]) {
        case '{':
            return ParseObject(value);
        case '[':
            return ParseArray(value);
        case '"': {
            std::string text;
            if (!ParseString(text)) {
                return false;
            }
            value.value = std::move(text);
            return true;
        }
        case 't':
            return ParseLiteral("true", JsonValue{true}, value);
        case 'f':
            return ParseLiteral("false", JsonValue{false}, value);
        case 'n':
            return ParseLiteral("null", JsonValue{nullptr}, value);
        default:
            return ParseNumber(value);
        }
    }

    bool ParseLiteral(std::string_view literal, JsonValue parsed, JsonValue& out) {
        if (text_.substr(position_, literal.size()) != literal) {
            return Fail("Invalid JSON literal");
        }
        position_ += literal.size();
        out = std::move(parsed);
        return true;
    }

    bool ParseObject(JsonValue& out) {
        if (!Consume('{')) {
            return false;
        }
        JsonValue::Object object;
        SkipWhitespace();
        if (Consume('}')) {
            out.value = std::move(object);
            return true;
        }
        while (true) {
            SkipWhitespace();
            std::string key;
            if (!ParseString(key)) {
                return false;
            }
            SkipWhitespace();
            if (!Consume(':')) {
                return Fail("Expected ':'");
            }
            JsonValue member;
            if (!ParseValue(member)) {
                return false;
            }
            object.insert_or_assign(std::move(key), std::move(member));
            SkipWhitespace();
            if (Consume('}')) {
                out.value = std::move(object);
                return true;
            }
            if (!Consume(',')) {
                return Fail("Expected ',' or '}'");
            }
        }
    }

    bool ParseArray(JsonValue& out) {
        if (!Consume('[')) {
            return false;
        }
        JsonValue::Array array;
        SkipWhitespace();
        if (Consume(']')) {
            out.value = std::move(array);
            return true;
        }
        while (true) {
            JsonValue member;
            if (!ParseValue(member)) {
                return false;
            }
            array.push_back(std::move(member));
            SkipWhitespace();
            if (Consume(']')) {
                out.value = std::move(array);
                return true;
            }
            if (!Consume(',')) {
                return Fail("Expected ',' or ']'");
            }
        }
    }

    static int HexDigit(char ch) {
        if (ch >= '0' && ch <= '9') {
            return ch - '0';
        }
        if (ch >= 'a' && ch <= 'f') {
            return ch - 'a' + 10;
        }
        if (ch >= 'A' && ch <= 'F') {
            return ch - 'A' + 10;
        }
        return -1;
    }

    bool ParseString(std::string& out) {
        if (!Consume('"')) {
            return Fail("Expected a JSON string");
        }
        std::string result;
        while (position_ < text_.size()) {
            const char ch = text_[position_++];
            if (ch == '"') {
                out = std::move(result);
                return true;
            }
            if (static_cast<unsigned char>(ch) < 0x20) {
                return Fail("Control character in string");
            }
            if (ch != '\\') {
                result.push_back(ch);
                continue;
            }
            if (position_ >= text_.size()) {
                return Fail("Invalid string escape");
            }
            const char escaped = text_[position_++];
            switch (escaped) {
            case '"':
            case '\\':
            case '/':
                result.push_back(escaped);
                break;
            case 'b':
                result.push_back('\b');
                break;
            case 'f':
                result.push_back('\f');
                break;
            case 'n':
                result.push_back('\n');
                break;
            case 'r':
                result.push_back('\r');
                break;
            case 't':
                result.push_back('\t');
                break;
            case 'u': {
                unsigned codepoint = 0;
                if (position_ + 4 > text_.size()) {
                    return Fail("Incomplete unicode escape");
                }
                for (int i = 0; i < 4; ++i) {
                    const int digit = HexDigit(text_[position_++]);
                    if (digit < 0) {
                        return Fail("Invalid unicode escape");
                    }
                    codepoint = codepoint * 16 + static_cast<unsigned>(digit);
                }
                // Config strings are normally UTF-8. Supporting the BMP escape keeps
                // hand-edited JSON valid without importing a JSON dependency.
                if (codepoint <= 0x7FF) {
                    result.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
                    result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
                } else {
                    result.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
                    result.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
                    result.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
                }
                break;
            }
            default:
                return Fail("Unsupported string escape");
            }
        }
        return Fail("Unterminated string");
    }

    bool ParseNumber(JsonValue& out) {
        const std::size_t start = position_;
        if (position_ < text_.size() && text_[position_] == '-') {
            ++position_;
        }
        while (position_ < text_.size() && isdigit(static_cast<unsigned char>(text_[position_]))) {
            ++position_;
        }
        if (position_ < text_.size() && text_[position_] == '.') {
            ++position_;
            while (position_ < text_.size() &&
                   isdigit(static_cast<unsigned char>(text_[position_]))) {
                ++position_;
            }
        }
        if (position_ < text_.size() &&
            (text_[position_] == 'e' || text_[position_] == 'E')) {
            ++position_;
            if (position_ < text_.size() &&
                (text_[position_] == '+' || text_[position_] == '-')) {
                ++position_;
            }
            while (position_ < text_.size() &&
                   isdigit(static_cast<unsigned char>(text_[position_]))) {
                ++position_;
            }
        }
        if (start == position_) {
            return Fail("Invalid JSON value");
        }
        try {
            out.value = std::stod(std::string(text_.substr(start, position_ - start)));
            return true;
        } catch (...) {
            return Fail("Invalid number");
        }
    }

    bool Fail(std::string message) {
        if (error_.empty()) {
            error_ = std::move(message);
        }
        return false;
    }

    std::string_view text_;
    std::size_t position_ = 0;
    std::string error_;
};

std::string EscapeJson(std::string_view text) {
    std::string result;
    result.reserve(text.size() + 8);
    for (const unsigned char ch : text) {
        switch (ch) {
        case '"':
            result += "\\\"";
            break;
        case '\\':
            result += "\\\\";
            break;
        case '\b':
            result += "\\b";
            break;
        case '\f':
            result += "\\f";
            break;
        case '\n':
            result += "\\n";
            break;
        case '\r':
            result += "\\r";
            break;
        case '\t':
            result += "\\t";
            break;
        default:
            if (ch < 0x20) {
                constexpr char hex[] = "0123456789ABCDEF";
                result += "\\u00";
                result.push_back(hex[ch >> 4]);
                result.push_back(hex[ch & 0x0F]);
            } else {
                result.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    return result;
}

std::wstring StringValue(const JsonValue& root, std::string_view key,
                         std::wstring fallback = {}) {
    const auto* value = root.Find(key);
    return value ? Utf8ToWide(value->StringOr({})) : std::move(fallback);
}

double NumberValue(const JsonValue& root, std::string_view key, double fallback) {
    const auto* value = root.Find(key);
    return value ? value->NumberOr(fallback) : fallback;
}

bool BoolValue(const JsonValue& root, std::string_view key, bool fallback) {
    const auto* value = root.Find(key);
    return value ? value->BoolOr(fallback) : fallback;
}

std::string ColorToHex(std::uint32_t color) {
    char buffer[9]{};
    std::snprintf(buffer, sizeof(buffer), "#%06X",
                  static_cast<unsigned>(color & 0x00FFFFFF));
    return buffer;
}

std::uint32_t HexToColor(std::wstring_view color, std::uint32_t fallback) {
    if (color.size() != 7 || color[0] != L'#') {
        return fallback;
    }
    wchar_t* end = nullptr;
    const unsigned long value = wcstoul(std::wstring(color.substr(1)).c_str(), &end, 16);
    return end && *end == L'\0' && value <= 0xFFFFFF ? value : fallback;
}

double Clamp(double value, double minimum, double maximum) {
    return std::clamp(value, minimum, maximum);
}

} // namespace

AppConfig LoadConfig(const std::wstring& path) {
    AppConfig config;
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open()) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        FILETIME fileTime{};
        if (SystemTimeToFileTime(&now, &fileTime)) {
            ULARGE_INTEGER value{};
            value.LowPart = fileTime.dwLowDateTime;
            value.HighPart = fileTime.dwHighDateTime;
            value.QuadPart += 30ULL * 24ULL * 60ULL * 60ULL * 10000000ULL;
            fileTime.dwLowDateTime = value.LowPart;
            fileTime.dwHighDateTime = value.HighPart;
            SYSTEMTIME target{};
            if (FileTimeToSystemTime(&fileTime, &target)) {
                config.targetDate =
                    FormatIsoDate(target.wYear, target.wMonth, target.wDay);
            }
        }
        if (config.targetDate.empty()) {
            config.targetDate = CurrentDateIso();
        }
        return config;
    }
    std::ostringstream contents;
    contents << stream.rdbuf();
    const auto text = contents.str();
    JsonValue root;
    std::string parseError;
    JsonParser parser(text);
    if (!parser.Parse(root, parseError)) {
        Logger::Instance().Error(L"配置文件 JSON 解析失败，使用默认设置：" +
                                 Utf8ToWide(parseError));
        return config;
    }
    config.imageFolder = StringValue(root, "imageFolder");
    config.targetDate = StringValue(root, "targetDate", CurrentDateIso());
    config.scalePercent = Clamp(NumberValue(root, "scalePercent", 100), 25, 250);
    config.offsetXPercent = Clamp(NumberValue(root, "offsetXPercent", 0), -100, 100);
    config.offsetYPercent = Clamp(NumberValue(root, "offsetYPercent", 0), -100, 100);
    config.opacityPercent = Clamp(NumberValue(root, "opacityPercent", 100), 0, 100);
    config.shadowPercent = Clamp(NumberValue(root, "shadowPercent", 35), 0, 100);
    config.shadowColor =
        HexToColor(StringValue(root, "shadowColor", L"#000000"), 0x000000);
    config.cornerPercent = Clamp(NumberValue(root, "cornerPercent", 8), 0, 50);
    config.reflection = BoolValue(root, "reflection", true);
    config.reflectionOpacityPercent =
        Clamp(NumberValue(root, "reflectionOpacityPercent", 55), 0, 100);
    config.reflectionBlurPercent =
        Clamp(NumberValue(root, "reflectionBlurPercent", 10), 0, 100);
    config.backgroundMode = static_cast<BackgroundMode>(
        std::clamp(static_cast<int>(NumberValue(root, "backgroundMode", 0)),
                   static_cast<int>(BackgroundMode::Solid),
                   static_cast<int>(BackgroundMode::CustomImage)));
    config.backgroundColor =
        HexToColor(StringValue(root, "backgroundColor", L"#182333"), 0x182333);
    config.customBackgroundPath = StringValue(root, "customBackgroundPath");
    config.backgroundBlurPercent =
        Clamp(NumberValue(root, "backgroundBlurPercent", 25), 0, 100);
    config.bingDailyRefresh = BoolValue(root, "bingDailyRefresh", true);
    config.autoStart = BoolValue(root, "autoStart", false);
    config.applyOnStart = BoolValue(root, "applyOnStart", true);
    config.windowX = static_cast<int>(
        NumberValue(root, "windowX", static_cast<double>(std::numeric_limits<int>::min())));
    config.windowY = static_cast<int>(
        NumberValue(root, "windowY", static_cast<double>(std::numeric_limits<int>::min())));
    config.windowWidth =
        std::max(1000, static_cast<int>(NumberValue(root, "windowWidth", 1280)));
    config.windowHeight =
        std::max(700, static_cast<int>(NumberValue(root, "windowHeight", 700)));
    return config;
}

bool SaveConfig(const AppConfig& config, const std::wstring& path,
                std::wstring& error) {
    std::ostringstream json;
    json << "{\n";
    json << "  \"version\": 1,\n";
    json << "  \"imageFolder\": \"" << EscapeJson(WideToUtf8(config.imageFolder)) << "\",\n";
    json << "  \"targetDate\": \"" << EscapeJson(WideToUtf8(config.targetDate)) << "\",\n";
    json << "  \"scalePercent\": " << config.scalePercent << ",\n";
    json << "  \"offsetXPercent\": " << config.offsetXPercent << ",\n";
    json << "  \"offsetYPercent\": " << config.offsetYPercent << ",\n";
    json << "  \"opacityPercent\": " << config.opacityPercent << ",\n";
    json << "  \"shadowPercent\": " << config.shadowPercent << ",\n";
    json << "  \"shadowColor\": \"" << ColorToHex(config.shadowColor) << "\",\n";
    json << "  \"cornerPercent\": " << config.cornerPercent << ",\n";
    json << "  \"reflection\": " << (config.reflection ? "true" : "false") << ",\n";
    json << "  \"reflectionOpacityPercent\": "
         << config.reflectionOpacityPercent << ",\n";
    json << "  \"reflectionBlurPercent\": " << config.reflectionBlurPercent
         << ",\n";
    json << "  \"backgroundMode\": " << static_cast<int>(config.backgroundMode) << ",\n";
    json << "  \"backgroundColor\": \"" << ColorToHex(config.backgroundColor) << "\",\n";
    json << "  \"customBackgroundPath\": \""
         << EscapeJson(WideToUtf8(config.customBackgroundPath)) << "\",\n";
    json << "  \"backgroundBlurPercent\": " << config.backgroundBlurPercent << ",\n";
    json << "  \"bingDailyRefresh\": " << (config.bingDailyRefresh ? "true" : "false") << ",\n";
    json << "  \"autoStart\": " << (config.autoStart ? "true" : "false") << ",\n";
    json << "  \"applyOnStart\": " << (config.applyOnStart ? "true" : "false") << ",\n";
    json << "  \"windowX\": " << config.windowX << ",\n";
    json << "  \"windowY\": " << config.windowY << ",\n";
    json << "  \"windowWidth\": " << config.windowWidth << ",\n";
    json << "  \"windowHeight\": " << config.windowHeight << "\n";
    json << "}\n";

    const auto temporary = path + L".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream.is_open()) {
            error = L"无法写入临时配置文件：" + temporary;
            return false;
        }
        const auto utf8 = json.str();
        stream.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        stream.flush();
        if (!stream.good()) {
            error = L"配置文件写入失败：" + temporary;
            return false;
        }
    }
    if (!MoveFileExW(temporary.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = L"无法替换配置文件，Win32 错误：" + std::to_wstring(GetLastError());
        return false;
    }
    return true;
}

} // namespace wc
