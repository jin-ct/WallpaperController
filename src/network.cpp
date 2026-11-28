#include "network.h"

#include "util.h"

#include <Windows.h>
#include <winhttp.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace wc {
namespace {

constexpr std::size_t kMaximumDownload = 32 * 1024 * 1024;

class InternetHandle {
public:
    explicit InternetHandle(HINTERNET handle = nullptr) : handle_(handle) {}
    ~InternetHandle() {
        if (handle_) {
            WinHttpCloseHandle(handle_);
        }
    }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
    InternetHandle(InternetHandle&& other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }
    InternetHandle& operator=(InternetHandle&& other) noexcept {
        if (this != &other) {
            if (handle_) {
                WinHttpCloseHandle(handle_);
            }
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }
    HINTERNET Get() const {
        return handle_;
    }
    explicit operator bool() const {
        return handle_ != nullptr;
    }

private:
    HINTERNET handle_ = nullptr;
};

bool CrackUrl(const std::wstring& url, std::wstring& host, std::wstring& path,
              INTERNET_PORT& port, bool& secure) {
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components)) {
        return false;
    }
    host.assign(components.lpszHostName, components.dwHostNameLength);
    path.assign(components.lpszUrlPath, components.dwUrlPathLength);
    if (components.lpszExtraInfo && components.dwExtraInfoLength > 0) {
        path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    }
    port = components.nPort;
    secure = components.nScheme == INTERNET_SCHEME_HTTPS;
    return true;
}

bool HttpGet(const std::wstring& url, std::vector<unsigned char>& body,
             std::wstring& error) {
    std::wstring host;
    std::wstring path;
    INTERNET_PORT port = 0;
    bool secure = false;
    if (!CrackUrl(url, host, path, port, secure)) {
        error = L"URL 解析失败";
        return false;
    }

    HINTERNET sessionHandle = WinHttpOpen(
        L"WallpaperController/1.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!sessionHandle) {
        // Automatic proxy mode is unavailable on Windows 7.
        sessionHandle = WinHttpOpen(
            L"WallpaperController/1.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    }
    InternetHandle session(sessionHandle);
    if (!session) {
        error = L"无法初始化 WinHTTP：" + std::to_wstring(GetLastError());
        return false;
    }
    DWORD secureProtocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    WinHttpSetOption(session.Get(), WINHTTP_OPTION_SECURE_PROTOCOLS,
                     &secureProtocols, sizeof(secureProtocols));
    WinHttpSetTimeouts(session.Get(), 5000, 5000, 7000, 10000);

    InternetHandle connection(WinHttpConnect(session.Get(), host.c_str(), port, 0));
    if (!connection) {
        error = L"无法连接必应服务器：" + std::to_wstring(GetLastError());
        return false;
    }

    const DWORD requestFlags =
        (secure ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_BYPASS_PROXY_CACHE;
    InternetHandle request(WinHttpOpenRequest(
        connection.Get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, requestFlags));
    if (!request) {
        error = L"无法创建网络请求：" + std::to_wstring(GetLastError());
        return false;
    }
    const wchar_t headers[] =
        L"Accept: application/json,image/jpeg,*/*\r\n"
        L"Accept-Language: zh-CN,zh;q=0.9,en;q=0.7\r\n"
        L"Cache-Control: no-cache, no-store\r\n"
        L"Pragma: no-cache\r\n";
    if (!WinHttpSendRequest(request.Get(), headers, static_cast<DWORD>(-1L),
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.Get(), nullptr)) {
        error = L"网络请求失败：" + std::to_wstring(GetLastError());
        return false;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(request.Get(),
                        WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                        WINHTTP_NO_HEADER_INDEX);
    if (status < 200 || status >= 300) {
        error = L"服务器返回 HTTP " + std::to_wstring(status);
        return false;
    }

    body.clear();
    while (true) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.Get(), &available)) {
            error = L"读取网络数据失败：" + std::to_wstring(GetLastError());
            return false;
        }
        if (available == 0) {
            break;
        }
        if (body.size() + available > kMaximumDownload) {
            error = L"下载内容超过 32 MB 限制";
            return false;
        }
        const std::size_t offset = body.size();
        body.resize(offset + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.Get(), body.data() + offset, available, &read)) {
            error = L"接收网络数据失败：" + std::to_wstring(GetLastError());
            return false;
        }
        body.resize(offset + read);
        if (read == 0) {
            break;
        }
    }
    if (body.empty()) {
        error = L"服务器返回了空响应";
        return false;
    }
    return true;
}

bool ParseJsonStringAt(std::string_view text, std::size_t& position,
                       std::string& result) {
    if (position >= text.size() || text[position] != '"') {
        return false;
    }
    ++position;
    result.clear();
    while (position < text.size()) {
        const char ch = text[position++];
        if (ch == '"') {
            return true;
        }
        if (ch != '\\') {
            result.push_back(ch);
            continue;
        }
        if (position >= text.size()) {
            return false;
        }
        const char escaped = text[position++];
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
            if (position + 4 > text.size()) {
                return false;
            }
            unsigned value = 0;
            for (int i = 0; i < 4; ++i) {
                const char digit = text[position++];
                value <<= 4;
                if (digit >= '0' && digit <= '9') {
                    value |= static_cast<unsigned>(digit - '0');
                } else if (digit >= 'a' && digit <= 'f') {
                    value |= static_cast<unsigned>(digit - 'a' + 10);
                } else if (digit >= 'A' && digit <= 'F') {
                    value |= static_cast<unsigned>(digit - 'A' + 10);
                } else {
                    return false;
                }
            }
            if (value <= 0x7F) {
                result.push_back(static_cast<char>(value));
            } else if (value <= 0x7FF) {
                result.push_back(static_cast<char>(0xC0 | (value >> 6)));
                result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
            } else {
                result.push_back(static_cast<char>(0xE0 | (value >> 12)));
                result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
                result.push_back(static_cast<char>(0x80 | (value & 0x3F)));
            }
            break;
        }
        default:
            return false;
        }
    }
    return false;
}

bool FindJsonProperty(std::string_view json, std::string_view key,
                      std::string& value) {
    const std::string pattern = "\"" + std::string(key) + "\"";
    std::size_t cursor = 0;
    while ((cursor = json.find(pattern, cursor)) != std::string_view::npos) {
        std::size_t position = cursor + pattern.size();
        while (position < json.size() &&
               (json[position] == ' ' || json[position] == '\t' ||
                json[position] == '\r' || json[position] == '\n')) {
            ++position;
        }
        if (position >= json.size() || json[position] != ':') {
            cursor = position;
            continue;
        }
        ++position;
        while (position < json.size() &&
               (json[position] == ' ' || json[position] == '\t' ||
                json[position] == '\r' || json[position] == '\n')) {
            ++position;
        }
        if (ParseJsonStringAt(json, position, value)) {
            return true;
        }
        cursor = position;
    }
    return false;
}

bool LooksLikeImage(const std::vector<unsigned char>& bytes) {
    if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 &&
        bytes[2] == 0xFF) {
        return true;
    }
    constexpr unsigned char pngSignature[] = {0x89, 0x50, 0x4E, 0x47,
                                              0x0D, 0x0A, 0x1A, 0x0A};
    return bytes.size() >= sizeof(pngSignature) &&
           std::equal(std::begin(pngSignature), std::end(pngSignature),
                      bytes.begin());
}

bool SaveImageBytes(const std::wstring& destinationPath,
                    const std::vector<unsigned char>& imageBytes,
                    std::wstring& error) {
    const auto temporary = destinationPath + L".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream.is_open()) {
            error = L"无法创建必应壁纸缓存文件";
            return false;
        }
        stream.write(reinterpret_cast<const char*>(imageBytes.data()),
                     static_cast<std::streamsize>(imageBytes.size()));
        stream.flush();
        if (!stream.good()) {
            error = L"必应壁纸缓存写入失败";
            return false;
        }
    }
    if (!MoveFileExW(temporary.c_str(), destinationPath.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = L"无法保存必应壁纸，Win32 错误：" +
                std::to_wstring(GetLastError());
        return false;
    }
    return true;
}

BingDownloadResult DownloadBingWallpaperImpl(const std::wstring& destinationPath,
                                             int width, int height) {
    BingDownloadResult result;
    result.imagePath = destinationPath;
    width = std::clamp(width, 640, 7680);
    height = std::clamp(height, 360, 4320);

    wchar_t randomUrl[256]{};
    swprintf_s(randomUrl,
               L"https://api.bimg.cc/random?w=%d&h=%d&mkt=zh-CN", width,
               height);
    std::vector<unsigned char> randomBytes;
    std::wstring randomError;
    if (HttpGet(randomUrl, randomBytes, randomError) &&
        LooksLikeImage(randomBytes) &&
        SaveImageBytes(destinationPath, randomBytes, result.error)) {
        result.copyright = L"Bing 随机壁纸";
        result.success = true;
        return result;
    }
    if (randomError.empty()) {
        randomError = result.error.empty() ? L"随机接口返回了无效图片"
                                           : result.error;
    }

    std::vector<unsigned char> body;
    if (!HttpGet(L"https://www.bing.com/HPImageArchive.aspx?format=js&idx=0&n=1&mkt=zh-CN",
                 body, result.error)) {
        result.error = L"随机接口失败：" + randomError + L"；每日接口失败：" +
                       result.error;
        return result;
    }

    const std::string json(reinterpret_cast<const char*>(body.data()), body.size());
    std::string relativeUrl;
    std::string copyright;
    if (!FindJsonProperty(json, "url", relativeUrl) || relativeUrl.empty()) {
        result.error = L"必应接口响应中没有有效图片地址";
        return result;
    }
    FindJsonProperty(json, "copyright", copyright);
    result.copyright = Utf8ToWide(copyright);

    std::wstring imageUrl;
    const auto wideRelative = Utf8ToWide(relativeUrl);
    if (wideRelative.starts_with(L"http://") || wideRelative.starts_with(L"https://")) {
        imageUrl = wideRelative;
    } else if (wideRelative.starts_with(L"/")) {
        imageUrl = L"https://www.bing.com" + wideRelative;
    } else {
        imageUrl = L"https://www.bing.com/" + wideRelative;
    }

    std::vector<unsigned char> imageBytes;
    if (!HttpGet(imageUrl, imageBytes, result.error)) {
        return result;
    }
    if (imageBytes.size() < 4 || imageBytes[0] != 0xFF || imageBytes[1] != 0xD8) {
        result.error = L"必应返回的数据不是有效 JPEG 图片";
        return result;
    }

    if (!SaveImageBytes(destinationPath, imageBytes, result.error)) {
        return result;
    }
    result.success = true;
    return result;
}

} // namespace

BingDownloadResult DownloadBingWallpaper(const std::wstring& destinationPath,
                                         int width, int height) {
    return DownloadBingWallpaperImpl(destinationPath, width, height);
}

} // namespace wc
