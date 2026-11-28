#include "app.h"

#include "app_info.h"
#include "config.h"
#include "date_matcher.h"
#include "image_engine.h"
#include "logger.h"
#include "network.h"
#include "resource.h"
#include "storage.h"
#include "util.h"

#include <CommCtrl.h>
#include <ShObjIdl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "comctl32.lib")

namespace wc {
namespace {

using Gdiplus::Color;
using Gdiplus::REAL;

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

using GetDpiForWindowFunction = UINT(WINAPI*)(HWND);
using GetDpiForSystemFunction = UINT(WINAPI*)();
using AdjustWindowRectExForDpiFunction =
    BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
using SetProcessDpiAwarenessContextFunction = BOOL(WINAPI*)(HANDLE);

UINT GetSystemDpiCompat() {
    static const auto getDpiForSystem =
        reinterpret_cast<GetDpiForSystemFunction>(GetProcAddress(
            GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
    if (getDpiForSystem) {
        return getDpiForSystem();
    }
    HDC dc = GetDC(nullptr);
    const int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 0;
    if (dc) {
        ReleaseDC(nullptr, dc);
    }
    return dpi > 0 ? static_cast<UINT>(dpi) : 96U;
}

UINT GetWindowDpiCompat(HWND window) {
    static const auto getDpiForWindow =
        reinterpret_cast<GetDpiForWindowFunction>(GetProcAddress(
            GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (getDpiForWindow) {
        return getDpiForWindow(window);
    }
    return GetSystemDpiCompat();
}

bool AdjustWindowRectCompat(LPRECT rectangle, DWORD style, BOOL menu,
                            DWORD extendedStyle, UINT dpi) {
    static const auto adjustForDpi =
        reinterpret_cast<AdjustWindowRectExForDpiFunction>(GetProcAddress(
            GetModuleHandleW(L"user32.dll"), "AdjustWindowRectExForDpi"));
    if (adjustForDpi) {
        return adjustForDpi(rectangle, style, menu, extendedStyle, dpi) != FALSE;
    }
    return AdjustWindowRectEx(rectangle, style, menu, extendedStyle) != FALSE;
}

void EnableDpiAwarenessCompat() {
    static const auto setDpiAwarenessContext =
        reinterpret_cast<SetProcessDpiAwarenessContextFunction>(GetProcAddress(
            GetModuleHandleW(L"user32.dll"),
            "SetProcessDpiAwarenessContext"));
    if (setDpiAwarenessContext) {
        const auto perMonitorAwareV2 =
            reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4));
        if (setDpiAwarenessContext(perMonitorAwareV2)) {
            return;
        }
    }
    SetProcessDPIAware();
}

constexpr wchar_t kWindowClass[] = L"WallpaperController.MainWindow";
constexpr wchar_t kWindowTitle[] = L"倒计时壁纸 " WC_APP_VERSION;
constexpr wchar_t kSingleInstanceMutex[] =
    L"Local\\WallpaperController.SingleInstance";
constexpr wchar_t kStartupRegistryValue[] = L"WallpaperController";
constexpr UINT kTrayMessage = WM_APP + 10;
constexpr UINT kBingCompleteMessage = WM_APP + 11;
constexpr UINT kActivateMessage = WM_APP + 12;
constexpr UINT_PTR kPreviewTimer = 1;
constexpr UINT_PTR kSaveTimer = 2;
constexpr UINT_PTR kDailyTimer = 3;
constexpr UINT kTrayId = 1;

enum ControlId {
    kTabRotation = 100,
    kTabForeground,
    kTabBackground,
    kApplyButton,

    kFolderLabel = 1100,
    kFolderEdit,
    kFolderBrowse,
    kDateLabel,
    kDatePicker,
    kAutoStart,
    kRotationHelp,

    kScaleLabel = 2100,
    kScaleValue,
    kScaleSlider,
    kOffsetXLabel,
    kOffsetXValue,
    kOffsetXSlider,
    kOffsetYLabel,
    kOffsetYValue,
    kOffsetYSlider,
    kOpacityLabel,
    kOpacityValue,
    kOpacitySlider,
    kShadowLabel,
    kShadowValue,
    kShadowSlider,
    kShadowColor,
    kCornerLabel,
    kCornerValue,
    kCornerSlider,
    kReflectionOpacityLabel,
    kReflectionOpacityValue,
    kReflectionOpacitySlider,
    kReflectionBlurLabel,
    kReflectionBlurValue,
    kReflectionBlurSlider,
    kReflection,
    kForegroundHelp,

    kBackgroundModeLabel = 3100,
    kBackgroundMode,
    kBackgroundColor,
    kBackgroundImage,
    kBingDaily,
    kBingRefresh,
    kBlurLabel,
    kBlurValue,
    kBlurSlider,
    kBackgroundHelp,
};

enum TrayMenuId {
    kMenuShow = 4001,
    kMenuApply,
    kMenuRefreshBing,
    kMenuAbout,
    kMenuExit,
};

struct BingThreadMessage {
    BingDownloadResult result;
    bool applyAfter = false;
};

std::wstring FormatResolution(int width, int height) {
    return std::to_wstring(width) + L" × " + std::to_wstring(height);
}

std::uint32_t ColorRefToRgb(COLORREF color) {
    return static_cast<std::uint32_t>(GetRValue(color)) << 16 |
           static_cast<std::uint32_t>(GetGValue(color)) << 8 |
           GetBValue(color);
}

COLORREF RgbToColorRef(std::uint32_t rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

bool ChooseRgbColor(HWND owner, std::uint32_t& color) {
    COLORREF customColors[16]{};
    CHOOSECOLORW chooser{};
    chooser.lStructSize = sizeof(chooser);
    chooser.hwndOwner = owner;
    chooser.rgbResult = RgbToColorRef(color);
    chooser.lpCustColors = customColors;
    chooser.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&chooser)) {
        return false;
    }
    color = ColorRefToRgb(chooser.rgbResult);
    return true;
}

std::wstring TrimForStatus(std::wstring text, std::size_t maximum) {
    if (text.size() <= maximum) {
        return text;
    }
    return text.substr(0, maximum - 1) + L"…";
}

void AddRoundedRectanglePath(Gdiplus::GraphicsPath& path,
                             const Gdiplus::RectF& rectangle,
                             Gdiplus::REAL diameter) {
    constexpr Gdiplus::REAL quarter = 90.0f;
    constexpr Gdiplus::REAL half = 180.0f;
    constexpr Gdiplus::REAL threeQuarters = 270.0f;
    path.AddArc(rectangle.X, rectangle.Y, diameter, diameter, half, quarter);
    path.AddArc(rectangle.X + rectangle.Width - diameter, rectangle.Y,
                diameter, diameter, threeQuarters, quarter);
    path.AddArc(rectangle.X + rectangle.Width - diameter,
                rectangle.Y + rectangle.Height - diameter, diameter, diameter,
                0.0f, quarter);
    path.AddArc(rectangle.X, rectangle.Y + rectangle.Height - diameter,
                diameter, diameter, quarter, quarter);
    path.CloseFigure();
}

bool IsCacheFromToday(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        return false;
    }
    const ULARGE_INTEGER time{{data.ftLastWriteTime.dwLowDateTime,
                               data.ftLastWriteTime.dwHighDateTime}};
    return SameLocalDay(static_cast<std::int64_t>(time.QuadPart), CurrentDateIso());
}

std::wstring MakeNewBingCachePath(const std::wstring& directory) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t filename[128]{};
    swprintf_s(filename, L"bing_cache_%04u%02u%02u_%02u%02u%02u_%llu.jpg",
               now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
               now.wSecond,
               static_cast<unsigned long long>(GetTickCount64()));
    return JoinPath(directory, filename);
}

class Application {
public:
    explicit Application(HINSTANCE instance) : instance_(instance) {}

    int Run(bool startHidden);

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                       LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    bool CreateMainWindow(bool startHidden);
    bool InitializePaths();
    void CreateFonts();
    void RecreateFonts();
    void CreateControls();
    void Layout();
    void SetControlFont(HWND control, HFONT font);
    HWND CreateStatic(std::wstring_view text, int id);
    HWND CreateSlider(int id, int minimum, int maximum);
    void UpdatePageVisibility();
    void SelectTab(int tab);
    void DrawButton(const DRAWITEMSTRUCT& item);
    void DrawTabs(HDC dc);
    void Paint();
    void PaintPreview(Gdiplus::Graphics& graphics, const RECT& client);
    void DrawStatusCard(Gdiplus::Graphics& graphics);
    void InvalidatePreview();
    int Scale(int logicalPixels) const;
    RECT LeftContentRect() const;
    RECT PreviewCardRect() const;

    void SyncControlsFromConfig();
    void SyncConfigFromSliders();
    void UpdateSliderLabels();
    void UpdateMatch();
    void UpdatePageHelp();
    void SetBackgroundModeFromCombo();
    void ResolveBackground(bool forceReload, bool applyAfterFetch);
    void StartBingFetch(bool applyAfterFetch);
    void OnBingComplete(BingThreadMessage* message);
    void RefreshBing(bool applyAfterFetch);
    void BrowseFolder();
    void BrowseBackgroundImage();
    void ChooseBackgroundColor();
    void ChooseShadowColor();
    void ApplyWallpaper(bool userInitiated);
    void SaveConfiguration();
    void ScheduleSave();
    void SetAutoStart(bool enabled);
    void ShowWindowFromTray();
    void HideToTray();
    void ShowTrayMenu();
    void ShowAbout();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayBalloon(std::wstring_view title, std::wstring_view text,
                         bool error);
    void ExitApplication();
    void OnCommand(WORD id, WORD notification, HWND control);
    void OnTimer(UINT_PTR id);
    void UpdateBackgroundControlStates();
    void SetControlText(int id, const std::wstring& text);
    std::wstring GetControlText(int id) const;

    HINSTANCE instance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON icon_ = nullptr;
    HFONT uiFont_ = nullptr;
    HFONT smallFont_ = nullptr;
    HFONT boldFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HBRUSH panelBrush_ = nullptr;
    HBRUSH editBrush_ = nullptr;
    int dpi_ = 96;
    bool startHidden_ = false;
    bool trayAdded_ = false;
    bool exiting_ = false;
    bool bingFetching_ = false;
    bool pendingApplyAfterBing_ = false;
    int activeTab_ = 0;
    bool lastTargetInPast_ = false;
    std::wstring statusMessage_;
    std::wstring backgroundNote_;

    std::wstring directory_;
    std::wstring configPath_;
    std::wstring logPath_;
    std::wstring outputPath_;
    std::wstring cacheDirectory_;
    std::wstring bingCachePath_;
    AppConfig config_;
    ImageRenderer renderer_;
    ImageMatch match_;
    std::thread bingThread_;

    std::unique_ptr<Gdiplus::Bitmap> previewCache_;
    int previewCacheWidth_ = 0;
    int previewCacheHeight_ = 0;
};

bool Application::InitializePaths() {
    directory_ = ExeDirectory();
    DataLayout layout;
    std::wstring layoutError;
    if (!PrepareDataLayout(directory_, layout, layoutError)) {
        MessageBoxW(nullptr, layoutError.c_str(), kWindowTitle,
                    MB_OK | MB_ICONERROR);
        return false;
    }
    configPath_ = layout.configFile.wstring();
    logPath_ = layout.logFile.wstring();
    outputPath_ = layout.wallpaperOutputFile.wstring();
    cacheDirectory_ = layout.cacheDirectory.wstring();
    bingCachePath_ = FindLatestBingCache(layout.cacheDirectory);
    Logger::Instance().Initialize(logPath_);
    CleanupCacheDirectory(layout.cacheDirectory, bingCachePath_);
    Logger::Instance().Info(
        L"数据目录已就绪；配置：" + layout.configDirectory.wstring() +
        L"；日志：" + layout.logsDirectory.wstring() +
        L"；缓存：" + layout.cacheDirectory.wstring());
    return true;
}

bool Application::CreateMainWindow(bool startHidden) {
    startHidden_ = startHidden;
    icon_ = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APP));
    if (!icon_) {
        icon_ = LoadIconW(nullptr, IDI_APPLICATION);
    }
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance_;
    windowClass.hIcon = icon_;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = nullptr;
    windowClass.lpszClassName = kWindowClass;
    windowClass.hIconSm = icon_;
    if (!RegisterClassExW(&windowClass) &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Logger::Instance().Exception(L"注册窗口类失败");
        return false;
    }

    dpi_ = GetSystemDpiCompat();
    RECT desired{0, 0, Scale(config_.windowWidth), Scale(config_.windowHeight)};
    AdjustWindowRectCompat(&desired, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi_);
    int width = desired.right - desired.left;
    int height = desired.bottom - desired.top;

    int x = config_.windowX;
    int y = config_.windowY;
    if (x == static_cast<int>(CW_USEDEFAULT) || y == static_cast<int>(CW_USEDEFAULT) ||
        x < -30000 || y < -30000) {
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        x = std::max(work.left, work.left + (work.right - work.left - width) / 2);
        y = std::max(work.top, work.top + (work.bottom - work.top - height) / 2);
    }

    hwnd_ = CreateWindowExW(
        0, kWindowClass, kWindowTitle,
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, width, height, nullptr,
        nullptr, instance_, this);
    if (!hwnd_) {
        Logger::Instance().Exception(L"创建主窗口失败");
        return false;
    }
    dpi_ = GetWindowDpiCompat(hwnd_);
    RecreateFonts();
    CreateControls();
    SyncControlsFromConfig();
    Layout();
    SelectTab(0);
    AddTrayIcon();

    UpdateMatch();
    ResolveBackground(false, config_.applyOnStart && !config_.imageFolder.empty());
    if (!bingFetching_ && config_.applyOnStart && !config_.imageFolder.empty()) {
        ApplyWallpaper(false);
    }
    SetTimer(hwnd_, kDailyTimer, 60 * 1000, nullptr);

    if (!startHidden_) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
    }
    UpdateWindow(hwnd_);
    return true;
}

void Application::CreateFonts() {
    auto create = [&](int pointSize, int weight) {
        return CreateFontW(
            -MulDiv(pointSize, dpi_, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            L"Microsoft YaHei UI");
    };
    uiFont_ = create(10, FW_NORMAL);
    smallFont_ = create(9, FW_NORMAL);
    boldFont_ = create(10, FW_SEMIBOLD);
    titleFont_ = create(18, FW_SEMIBOLD);
    panelBrush_ = CreateSolidBrush(RGB(244, 247, 250));
    editBrush_ = CreateSolidBrush(RGB(255, 255, 255));
}

void Application::RecreateFonts() {
    auto destroy = [](HFONT& font) {
        if (font) {
            DeleteObject(font);
            font = nullptr;
        }
    };
    destroy(uiFont_);
    destroy(smallFont_);
    destroy(boldFont_);
    destroy(titleFont_);
    if (panelBrush_) {
        DeleteObject(panelBrush_);
    }
    if (editBrush_) {
        DeleteObject(editBrush_);
    }
    CreateFonts();
    EnumChildWindows(
        hwnd_,
        [](HWND child, LPARAM parameter) -> BOOL {
            auto* self = reinterpret_cast<Application*>(parameter);
            const int id = GetDlgCtrlID(child);
            HFONT font = self->uiFont_;
            if (id == kApplyButton) {
                font = self->boldFont_;
            } else if (id == kFolderLabel || id == kDateLabel ||
                       id == kScaleLabel || id == kOffsetXLabel ||
                       id == kOffsetYLabel || id == kOpacityLabel ||
                       id == kShadowLabel || id == kCornerLabel ||
                       id == kReflectionOpacityLabel ||
                       id == kReflectionBlurLabel ||
                       id == kBackgroundModeLabel || id == kBlurLabel) {
                font = self->boldFont_;
            } else if (id == kRotationHelp || id == kForegroundHelp ||
                       id == kBackgroundHelp) {
                font = self->smallFont_;
            }
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(this));
    InvalidateRect(hwnd_, nullptr, FALSE);
}

HWND Application::CreateStatic(std::wstring_view text, int id) {
    HWND control = CreateWindowExW(
        0, L"STATIC", std::wstring(text).c_str(),
        WS_CHILD | SS_LEFT | SS_NOPREFIX, 0, 0, 10, 10, hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    SetControlFont(control, uiFont_);
    return control;
}

HWND Application::CreateSlider(int id, int minimum, int maximum) {
    HWND slider = CreateWindowExW(
        0, TRACKBAR_CLASSW, L"",
        WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 10, 10, hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(minimum, maximum));
    SendMessageW(slider, TBM_SETPAGESIZE, 0, 5);
    SendMessageW(slider, TBM_SETLINESIZE, 0, 1);
    SendMessageW(slider, TBM_SETTHUMBLENGTH, Scale(28), 0);
    SetWindowTheme(slider, L"Explorer", nullptr);
    SetControlFont(slider, uiFont_);
    return slider;
}

void Application::CreateControls() {
    const DWORD tabStyle = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW;
    CreateWindowExW(0, L"BUTTON", L"轮换", tabStyle, 0, 0, 10, 10, hwnd_,
                    reinterpret_cast<HMENU>(kTabRotation), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"前景", tabStyle, 0, 0, 10, 10, hwnd_,
                    reinterpret_cast<HMENU>(kTabForeground), instance_, nullptr);
    CreateWindowExW(0, L"BUTTON", L"背景", tabStyle, 0, 0, 10, 10, hwnd_,
                    reinterpret_cast<HMENU>(kTabBackground), instance_, nullptr);
    HWND apply = CreateWindowExW(
        0, L"BUTTON", L"立即应用到桌面", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                         BS_OWNERDRAW,
        0, 0, 10, 10, hwnd_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kApplyButton)), instance_,
        nullptr);
    SetControlFont(apply, boldFont_);

    CreateStatic(L"图片文件夹", kFolderLabel);
    HWND folderEdit = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY, 0, 0, 10, 10,
        hwnd_, reinterpret_cast<HMENU>(kFolderEdit), instance_, nullptr);
    SetControlFont(folderEdit, uiFont_);
    SetWindowTheme(folderEdit, L"Explorer", nullptr);
    HWND browse = CreateWindowExW(
        0, L"BUTTON", L"选择…", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(kFolderBrowse), instance_,
        nullptr);
    SetControlFont(browse, uiFont_);

    CreateStatic(L"目标日期", kDateLabel);
    HWND date = CreateWindowExW(
        0, DATETIMEPICK_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | DTS_SHORTDATEFORMAT, 0, 0, 10, 10,
        hwnd_, reinterpret_cast<HMENU>(kDatePicker), instance_, nullptr);
    DateTime_SetFormat(date, L"yyyy-MM-dd");
    SetControlFont(date, uiFont_);
    HWND autostart = CreateWindowExW(
        0, L"BUTTON", L"随 Windows 启动（后台运行）",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10, 10,
        hwnd_, reinterpret_cast<HMENU>(kAutoStart), instance_, nullptr);
    SetControlFont(autostart, uiFont_);
    HWND rotationHelp = CreateStatic(
        L"文件名可包含倒计时，如“23.jpg”“倒计时23天.jpg”或"
        L"“还有二十三天.png”。每天启动及跨日后自动重新匹配。",
        kRotationHelp);
    SetWindowLongPtrW(rotationHelp, GWL_STYLE,
                      GetWindowLongPtrW(rotationHelp, GWL_STYLE) | SS_WORDELLIPSIS);

    auto createSliderRow = [&](const wchar_t* title, int labelId, int valueId,
                               int sliderId, int minimum, int maximum) {
        CreateStatic(title, labelId);
        CreateStatic(L"", valueId);
        HWND slider = CreateSlider(sliderId, minimum, maximum);
        SendMessageW(GetDlgItem(hwnd_, valueId), WM_SETFONT,
                     reinterpret_cast<WPARAM>(boldFont_), TRUE);
        return slider;
    };
    createSliderRow(L"缩放", kScaleLabel, kScaleValue, kScaleSlider, 25, 250);
    createSliderRow(L"横向偏移", kOffsetXLabel, kOffsetXValue, kOffsetXSlider,
                    -100, 100);
    createSliderRow(L"纵向偏移", kOffsetYLabel, kOffsetYValue, kOffsetYSlider,
                    -100, 100);
    createSliderRow(L"不透明度", kOpacityLabel, kOpacityValue, kOpacitySlider,
                    0, 100);
    createSliderRow(L"阴影", kShadowLabel, kShadowValue, kShadowSlider, 0, 100);
    createSliderRow(L"圆角", kCornerLabel, kCornerValue, kCornerSlider, 0, 50);
    createSliderRow(L"倒影不透明度", kReflectionOpacityLabel,
                    kReflectionOpacityValue, kReflectionOpacitySlider, 0, 100);
    createSliderRow(L"倒影模糊", kReflectionBlurLabel, kReflectionBlurValue,
                    kReflectionBlurSlider, 0, 100);
    HWND shadowColor = CreateWindowExW(
        0, L"BUTTON", L"阴影颜色",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 10, 10,
        hwnd_, reinterpret_cast<HMENU>(kShadowColor), instance_, nullptr);
    SetControlFont(shadowColor, uiFont_);
    HWND reflection = CreateWindowExW(
        0, L"BUTTON", L"显示底部倒影", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                              BS_AUTOCHECKBOX,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(kReflection), instance_,
        nullptr);
    SetControlFont(reflection, uiFont_);
    CreateStatic(L"缩放与偏移按画布尺寸计算；所有参数会实时更新右侧预览。",
                 kForegroundHelp);

    CreateStatic(L"画布背景", kBackgroundModeLabel);
    HWND backgroundCombo = CreateWindowExW(
        0, WC_COMBOBOXW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 10, 200, hwnd_, reinterpret_cast<HMENU>(kBackgroundMode),
        instance_, nullptr);
    ComboBox_AddString(backgroundCombo, L"纯色");
    ComboBox_AddString(backgroundCombo, L"必应随机壁纸");
    ComboBox_AddString(backgroundCombo, L"手动选择图片");
    SetControlFont(backgroundCombo, uiFont_);
    HWND color = CreateWindowExW(
        0, L"BUTTON", L"选择背景颜色", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                         BS_OWNERDRAW,
        0, 0, 10, 10, hwnd_, reinterpret_cast<HMENU>(kBackgroundColor),
        instance_, nullptr);
    SetControlFont(color, uiFont_);
    HWND image = CreateWindowExW(
        0, L"BUTTON", L"选择背景图片…",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, hwnd_,
        reinterpret_cast<HMENU>(kBackgroundImage), instance_, nullptr);
    SetControlFont(image, uiFont_);
    HWND daily = CreateWindowExW(
        0, L"BUTTON", L"必应背景每天自动更换",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 10, 10,
        hwnd_, reinterpret_cast<HMENU>(kBingDaily), instance_, nullptr);
    SetControlFont(daily, uiFont_);
    HWND refresh = CreateWindowExW(
        0, L"BUTTON", L"换一张必应背景",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 10, 10, hwnd_,
        reinterpret_cast<HMENU>(kBingRefresh), instance_, nullptr);
    SetControlFont(refresh, uiFont_);
    createSliderRow(L"背景模糊", kBlurLabel, kBlurValue, kBlurSlider, 0, 100);
    CreateStatic(L"每次换图会请求随机必应图片；离线时继续使用最后一次缓存。",
                 kBackgroundHelp);
}

void Application::SetControlFont(HWND control, HFONT font) {
    if (control) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
}

int Application::Scale(int logicalPixels) const {
    return MulDiv(logicalPixels, dpi_, 96);
}

RECT Application::LeftContentRect() const {
    RECT client{};
    GetClientRect(hwnd_, &client);
    return {Scale(24), Scale(148), Scale(406), client.bottom - Scale(82)};
}

RECT Application::PreviewCardRect() const {
    RECT client{};
    GetClientRect(hwnd_, &client);
    return {Scale(454), Scale(24), client.right - Scale(24),
            client.bottom - Scale(24)};
}

void Application::Layout() {
    if (!hwnd_) {
        return;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    const int left = Scale(24);
    const int tabTop = Scale(82);
    const int tabGap = Scale(8);
    const int contentWidth = Scale(382);
    const int tabWidth = (contentWidth - tabGap * 2) / 3;
    MoveWindow(GetDlgItem(hwnd_, kTabRotation), left, tabTop, tabWidth, Scale(42),
               TRUE);
    MoveWindow(GetDlgItem(hwnd_, kTabForeground), left + tabWidth + tabGap,
               tabTop, tabWidth, Scale(42), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kTabBackground),
               left + (tabWidth + tabGap) * 2, tabTop, tabWidth, Scale(42), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kApplyButton), left,
               client.bottom - Scale(62), contentWidth, Scale(46), TRUE);

    const int y0 = Scale(148);
    MoveWindow(GetDlgItem(hwnd_, kFolderLabel), left, y0, contentWidth, Scale(22),
               TRUE);
    MoveWindow(GetDlgItem(hwnd_, kFolderEdit), left, y0 + Scale(24),
               contentWidth - Scale(89), Scale(40), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kFolderBrowse), left + contentWidth - Scale(82),
               y0 + Scale(24), Scale(82), Scale(40), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kDateLabel), left, y0 + Scale(77),
               contentWidth, Scale(22), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kDatePicker), left, y0 + Scale(101),
               Scale(220), Scale(38), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kAutoStart), left, y0 + Scale(149),
               contentWidth, Scale(36), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kRotationHelp), left, y0 + Scale(346),
               contentWidth, Scale(72), TRUE);

    const int foregroundTop = y0;
    const int columnGap = Scale(14);
    const int cellWidth = (contentWidth - columnGap) / 2;
    auto placeSliderCell = [&](int labelId, int valueId, int sliderId,
                               int row, int column) {
        const int top = foregroundTop + Scale(row * 70);
        const int x = left + (cellWidth + columnGap) * column;
        MoveWindow(GetDlgItem(hwnd_, labelId), x, top,
                   cellWidth - Scale(58), Scale(21), TRUE);
        MoveWindow(GetDlgItem(hwnd_, valueId), x + cellWidth - Scale(58),
                   top, Scale(58), Scale(21), TRUE);
        MoveWindow(GetDlgItem(hwnd_, sliderId), x, top + Scale(20),
                   cellWidth, Scale(34), TRUE);
    };
    placeSliderCell(kScaleLabel, kScaleValue, kScaleSlider, 0, 0);
    placeSliderCell(kCornerLabel, kCornerValue, kCornerSlider, 0, 1);
    placeSliderCell(kOffsetXLabel, kOffsetXValue, kOffsetXSlider, 1, 0);
    placeSliderCell(kOffsetYLabel, kOffsetYValue, kOffsetYSlider, 1, 1);
    placeSliderCell(kOpacityLabel, kOpacityValue, kOpacitySlider, 2, 0);
    placeSliderCell(kShadowLabel, kShadowValue, kShadowSlider, 2, 1);
    placeSliderCell(kReflectionOpacityLabel, kReflectionOpacityValue,
                    kReflectionOpacitySlider, 3, 0);
    placeSliderCell(kReflectionBlurLabel, kReflectionBlurValue,
                    kReflectionBlurSlider, 3, 1);
    MoveWindow(GetDlgItem(hwnd_, kReflection), left,
               foregroundTop + Scale(276), contentWidth, Scale(36), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kShadowColor), left,
               foregroundTop + Scale(322), contentWidth, Scale(42), TRUE);
    const int applyTop = client.bottom - Scale(62);
    const bool showForegroundHelp = applyTop >= Scale(574);
    ShowWindow(GetDlgItem(hwnd_, kForegroundHelp),
               showForegroundHelp ? SW_SHOW : SW_HIDE);
    if (showForegroundHelp) {
        MoveWindow(GetDlgItem(hwnd_, kForegroundHelp), left,
                   foregroundTop + Scale(378), contentWidth, Scale(44), TRUE);
    }

    MoveWindow(GetDlgItem(hwnd_, kBackgroundModeLabel), left, y0, contentWidth,
               Scale(22), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBackgroundMode), left, y0 + Scale(24),
               contentWidth, Scale(210), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBackgroundColor), left, y0 + Scale(78),
               (contentWidth - Scale(10)) / 2, Scale(42), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBackgroundImage),
               left + (contentWidth + Scale(10)) / 2, y0 + Scale(78),
               (contentWidth - Scale(10)) / 2, Scale(42), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBingDaily), left, y0 + Scale(133),
               contentWidth, Scale(36), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBingRefresh), left, y0 + Scale(175),
               contentWidth, Scale(40), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBlurLabel), left, y0 + Scale(231),
               contentWidth, Scale(22), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBlurValue),
               left + contentWidth - Scale(80), y0 + Scale(231), Scale(80),
               Scale(22), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBlurSlider), left, y0 + Scale(252),
               contentWidth, Scale(38), TRUE);
    MoveWindow(GetDlgItem(hwnd_, kBackgroundHelp), left, y0 + Scale(304),
               contentWidth, Scale(66), TRUE);

    InvalidatePreview();
}

void Application::UpdatePageVisibility() {
    EnumChildWindows(
        hwnd_,
        [](HWND child, LPARAM parameter) -> BOOL {
            auto* self = reinterpret_cast<Application*>(parameter);
            const int id = GetDlgCtrlID(child);
            if (id >= 1000 && id < 4000) {
                const int page = id / 1000 - 1;
                bool visible = page == self->activeTab_;
                if (visible && id == kForegroundHelp) {
                    RECT client{};
                    GetClientRect(self->hwnd_, &client);
                    visible = client.bottom - self->Scale(62) >= self->Scale(574);
                }
                ShowWindow(child, visible ? SW_SHOW : SW_HIDE);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(this));
    UpdateBackgroundControlStates();
}

void Application::SelectTab(int tab) {
    activeTab_ = std::clamp(tab, 0, 2);
    UpdatePageVisibility();
    InvalidateRect(GetDlgItem(hwnd_, kTabRotation), nullptr, TRUE);
    InvalidateRect(GetDlgItem(hwnd_, kTabForeground), nullptr, TRUE);
    InvalidateRect(GetDlgItem(hwnd_, kTabBackground), nullptr, TRUE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Application::SyncControlsFromConfig() {
    SetControlText(kFolderEdit, config_.imageFolder.empty()
                                    ? L"尚未选择"
                                    : config_.imageFolder);
    int year = 0;
    int month = 0;
    int day = 0;
    if (!ParseIsoDate(config_.targetDate, year, month, day)) {
        const auto today = CurrentDateIso();
        ParseIsoDate(today, year, month, day);
    }
    SYSTEMTIME date{};
    date.wYear = static_cast<WORD>(year);
    date.wMonth = static_cast<WORD>(month);
    date.wDay = static_cast<WORD>(day);
    DateTime_SetSystemtime(GetDlgItem(hwnd_, kDatePicker), GDT_VALID, &date);

    Button_SetCheck(GetDlgItem(hwnd_, kAutoStart),
                    config_.autoStart ? BST_CHECKED : BST_UNCHECKED);
    SendMessageW(GetDlgItem(hwnd_, kScaleSlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(std::lround(config_.scalePercent)));
    SendMessageW(GetDlgItem(hwnd_, kOffsetXSlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(std::lround(config_.offsetXPercent)));
    SendMessageW(GetDlgItem(hwnd_, kOffsetYSlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(std::lround(config_.offsetYPercent)));
    SendMessageW(GetDlgItem(hwnd_, kOpacitySlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(std::lround(config_.opacityPercent)));
    SendMessageW(GetDlgItem(hwnd_, kShadowSlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(std::lround(config_.shadowPercent)));
    SendMessageW(GetDlgItem(hwnd_, kCornerSlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(std::lround(config_.cornerPercent)));
    SendMessageW(GetDlgItem(hwnd_, kReflectionOpacitySlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(
                     std::lround(config_.reflectionOpacityPercent)));
    SendMessageW(GetDlgItem(hwnd_, kReflectionBlurSlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(
                     std::lround(config_.reflectionBlurPercent)));
    SendMessageW(GetDlgItem(hwnd_, kBlurSlider), TBM_SETPOS, TRUE,
                 static_cast<LPARAM>(std::lround(config_.backgroundBlurPercent)));
    Button_SetCheck(GetDlgItem(hwnd_, kReflection),
                    config_.reflection ? BST_CHECKED : BST_UNCHECKED);
    EnableWindow(GetDlgItem(hwnd_, kReflectionOpacitySlider),
                 config_.reflection);
    EnableWindow(GetDlgItem(hwnd_, kReflectionBlurSlider), config_.reflection);
    Button_SetCheck(GetDlgItem(hwnd_, kBingDaily),
                    config_.bingDailyRefresh ? BST_CHECKED : BST_UNCHECKED);
    ComboBox_SetCurSel(GetDlgItem(hwnd_, kBackgroundMode),
                       static_cast<int>(config_.backgroundMode));
    UpdateSliderLabels();
    UpdateBackgroundControlStates();
}

void Application::SyncConfigFromSliders() {
    config_.scalePercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kScaleSlider), TBM_GETPOS, 0, 0));
    config_.offsetXPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kOffsetXSlider), TBM_GETPOS, 0, 0));
    config_.offsetYPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kOffsetYSlider), TBM_GETPOS, 0, 0));
    config_.opacityPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kOpacitySlider), TBM_GETPOS, 0, 0));
    config_.shadowPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kShadowSlider), TBM_GETPOS, 0, 0));
    config_.cornerPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kCornerSlider), TBM_GETPOS, 0, 0));
    config_.reflectionOpacityPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kReflectionOpacitySlider),
                     TBM_GETPOS, 0, 0));
    config_.reflectionBlurPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kReflectionBlurSlider),
                     TBM_GETPOS, 0, 0));
    config_.backgroundBlurPercent = static_cast<double>(
        SendMessageW(GetDlgItem(hwnd_, kBlurSlider), TBM_GETPOS, 0, 0));
    UpdateSliderLabels();
    InvalidatePreview();
    ScheduleSave();
}

void Application::UpdateSliderLabels() {
    SetControlText(kScaleValue, FormatPercent(config_.scalePercent));
    SetControlText(kOffsetXValue, FormatPercent(config_.offsetXPercent));
    SetControlText(kOffsetYValue, FormatPercent(config_.offsetYPercent));
    SetControlText(kOpacityValue, FormatPercent(config_.opacityPercent));
    SetControlText(kShadowValue, FormatPercent(config_.shadowPercent));
    SetControlText(kCornerValue, FormatPercent(config_.cornerPercent));
    SetControlText(kReflectionOpacityValue,
                   FormatPercent(config_.reflectionOpacityPercent));
    SetControlText(kReflectionBlurValue,
                   FormatPercent(config_.reflectionBlurPercent));
    SetControlText(kBlurValue, FormatPercent(config_.backgroundBlurPercent));
}

void Application::UpdateMatch() {
    const int rawDays = DaysUntilIsoDate(config_.targetDate);
    lastTargetInPast_ = rawDays < 0;
    const int matchingDays = std::max(0, rawDays);
    match_ = FindImageForCountdown(config_.imageFolder, matchingDays);
    if (match_.found) {
        std::wstring loadError;
        if (!renderer_.SetForeground(match_.path, loadError)) {
            match_.found = false;
            match_.error = loadError;
        }
    } else {
        renderer_.ClearForeground();
    }
    statusMessage_.clear();
    InvalidatePreview();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Application::UpdatePageHelp() {
    std::wstring text =
        L"随机接口失败时自动回退到 Bing 每日图片；离线继续使用缓存。";
    if (!backgroundNote_.empty()) {
        text = backgroundNote_ + L"\n" + text;
    }
    SetControlText(kBackgroundHelp, text);
}

void Application::SetBackgroundModeFromCombo() {
    const int selection = ComboBox_GetCurSel(GetDlgItem(hwnd_, kBackgroundMode));
    config_.backgroundMode = static_cast<BackgroundMode>(std::clamp(selection, 0, 2));
    ResolveBackground(false, false);
    UpdateBackgroundControlStates();
    InvalidatePreview();
    ScheduleSave();
}

void Application::ResolveBackground(bool forceReload, bool applyAfterFetch) {
    backgroundNote_.clear();
    if (config_.backgroundMode == BackgroundMode::Solid) {
        renderer_.ClearBackground();
        UpdatePageHelp();
        InvalidatePreview();
        return;
    }
    if (config_.backgroundMode == BackgroundMode::CustomImage) {
        if (config_.customBackgroundPath.empty()) {
            renderer_.ClearBackground();
            backgroundNote_ = L"尚未选择自定义背景图片。";
        } else {
            std::wstring error;
            if (!renderer_.SetBackground(config_.customBackgroundPath, forceReload,
                                         error)) {
                renderer_.ClearBackground();
                backgroundNote_ = TrimForStatus(error, 84);
                Logger::Instance().Error(L"加载自定义背景失败：" + error);
            } else {
                backgroundNote_ =
                    L"自定义背景：" +
                    TrimForStatus(FileNameOnly(config_.customBackgroundPath), 40);
            }
        }
        UpdatePageHelp();
        InvalidatePreview();
        return;
    }

    const bool cacheExists = std::filesystem::exists(bingCachePath_);
    if (cacheExists) {
        std::wstring error;
        if (!renderer_.SetBackground(bingCachePath_, forceReload, error)) {
            renderer_.ClearBackground();
            backgroundNote_ = TrimForStatus(error, 84);
        } else {
            backgroundNote_ = L"必应背景已从缓存载入";
        }
    } else {
        renderer_.ClearBackground();
        backgroundNote_ = L"正在获取必应每日壁纸…";
    }
    const bool refreshRequired =
        forceReload || !cacheExists ||
        (config_.bingDailyRefresh && !IsCacheFromToday(bingCachePath_));
    if (refreshRequired) {
        StartBingFetch(applyAfterFetch);
    }
    UpdatePageHelp();
    InvalidatePreview();
}

void Application::StartBingFetch(bool applyAfterFetch) {
    if (bingFetching_) {
        pendingApplyAfterBing_ = pendingApplyAfterBing_ || applyAfterFetch;
        return;
    }
    bingFetching_ = true;
    pendingApplyAfterBing_ = applyAfterFetch;
    UpdateBackgroundControlStates();
    backgroundNote_ = L"正在从必应下载每日壁纸…";
    UpdatePageHelp();
    SetWindowTextW(GetDlgItem(hwnd_, kBingRefresh), L"正在刷新…");
    const std::wstring destination = MakeNewBingCachePath(cacheDirectory_);
    int screenWidth = 1920;
    int screenHeight = 1080;
    PrimaryScreenSize(screenWidth, screenHeight);
    bingThread_ = std::thread([this, destination, screenWidth, screenHeight]() {
        auto result =
            DownloadBingWallpaper(destination, screenWidth, screenHeight);
        auto* message = new BingThreadMessage{std::move(result), false};
        if (!PostMessageW(hwnd_, kBingCompleteMessage, 0,
                          reinterpret_cast<LPARAM>(message))) {
            delete message;
        }
    });
}

void Application::OnBingComplete(BingThreadMessage* message) {
    std::unique_ptr<BingThreadMessage> holder(message);
    if (bingThread_.joinable()) {
        bingThread_.join();
    }
    bingFetching_ = false;
    bool newBackgroundReady = false;
    SetWindowTextW(GetDlgItem(hwnd_, kBingRefresh), L"换一张必应背景");
    if (holder->result.success) {
        Logger::Instance().Info(L"必应壁纸下载成功：" + holder->result.imagePath +
                                (holder->result.copyright.empty()
                                     ? L""
                                     : L"；" + holder->result.copyright));
        std::wstring error;
        bingCachePath_ = holder->result.imagePath;
        if (renderer_.SetBackground(bingCachePath_, true, error)) {
            newBackgroundReady = true;
            backgroundNote_ = holder->result.copyright.empty()
                                  ? L"必应随机壁纸已刷新"
                                  : L"必应壁纸：" +
                                        TrimForStatus(holder->result.copyright, 66);
        } else {
            backgroundNote_ = L"必应壁纸已下载，但预览加载失败";
            Logger::Instance().Error(error);
        }
        if (pendingApplyAfterBing_) {
            ShowTrayBalloon(L"壁纸已更新", L"新的随机必应背景已就绪", false);
        }
    } else {
        Logger::Instance().Error(L"必应壁纸下载失败：" + holder->result.error);
        backgroundNote_ = TrimForStatus(holder->result.error, 84);
        if (!std::filesystem::exists(bingCachePath_)) {
            renderer_.ClearBackground();
        }
    }
    const bool shouldApply = pendingApplyAfterBing_ && newBackgroundReady;
    pendingApplyAfterBing_ = false;
    UpdateBackgroundControlStates();
    UpdatePageHelp();
    CleanupCacheDirectory(cacheDirectory_, bingCachePath_);
    InvalidatePreview();
    if (shouldApply) {
        ApplyWallpaper(false);
    }
}

void Application::RefreshBing(bool applyAfterFetch) {
    if (config_.backgroundMode != BackgroundMode::Bing) {
        MessageBoxW(hwnd_, L"请先将画布背景切换为“必应随机壁纸”。",
                    kWindowTitle, MB_OK | MB_ICONINFORMATION);
        return;
    }
    ResolveBackground(true, applyAfterFetch);
}

void Application::BrowseFolder() {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog)))) {
        return;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                       FOS_PATHMUSTEXIST);
    if (!config_.imageFolder.empty()) {
        IShellItem* initial = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(config_.imageFolder.c_str(),
                                                  nullptr, IID_PPV_ARGS(&initial)))) {
            dialog->SetFolder(initial);
            initial->Release();
        }
    }
    std::wstring selected;
    if (SUCCEEDED(dialog->Show(hwnd_))) {
        IShellItem* result = nullptr;
        if (SUCCEEDED(dialog->GetResult(&result))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                selected = path;
                CoTaskMemFree(path);
            }
            result->Release();
        }
    }
    dialog->Release();
    if (!selected.empty()) {
        config_.imageFolder = selected;
        SetControlText(kFolderEdit, selected);
        UpdateMatch();
        ScheduleSave();
        Logger::Instance().Info(L"轮换文件夹已设置为：" + selected);
    }
}

void Application::BrowseBackgroundImage() {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog)))) {
        return;
    }
    COMDLG_FILTERSPEC filters[] = {
        {L"图片", L"*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff;*.webp"},
        {L"所有文件", L"*.*"},
    };
    dialog->SetFileTypes(2, filters);
    dialog->SetFileTypeIndex(1);
    dialog->SetTitle(L"选择画布背景图片");
    std::wstring selected;
    if (SUCCEEDED(dialog->Show(hwnd_))) {
        IShellItem* result = nullptr;
        if (SUCCEEDED(dialog->GetResult(&result))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                selected = path;
                CoTaskMemFree(path);
            }
            result->Release();
        }
    }
    dialog->Release();
    if (!selected.empty()) {
        config_.customBackgroundPath = selected;
        config_.backgroundMode = BackgroundMode::CustomImage;
        ComboBox_SetCurSel(GetDlgItem(hwnd_, kBackgroundMode), 2);
        ResolveBackground(true, false);
        UpdateBackgroundControlStates();
        ScheduleSave();
        Logger::Instance().Info(L"自定义背景已设置为：" + selected);
    }
}

void Application::ChooseBackgroundColor() {
    if (ChooseRgbColor(hwnd_, config_.backgroundColor)) {
        config_.backgroundMode = BackgroundMode::Solid;
        ComboBox_SetCurSel(GetDlgItem(hwnd_, kBackgroundMode), 0);
        ResolveBackground(false, false);
        UpdateBackgroundControlStates();
        InvalidateRect(GetDlgItem(hwnd_, kBackgroundColor), nullptr, TRUE);
        ScheduleSave();
    }
}

void Application::ChooseShadowColor() {
    if (ChooseRgbColor(hwnd_, config_.shadowColor)) {
        InvalidateRect(GetDlgItem(hwnd_, kShadowColor), nullptr, TRUE);
        InvalidatePreview();
        ScheduleSave();
    }
}

void Application::UpdateBackgroundControlStates() {
    const bool bingSelected = config_.backgroundMode == BackgroundMode::Bing;
    EnableWindow(GetDlgItem(hwnd_, kBingDaily), bingSelected);
    EnableWindow(GetDlgItem(hwnd_, kBingRefresh), bingSelected && !bingFetching_);
    SetWindowTextW(GetDlgItem(hwnd_, kBingRefresh),
                   bingFetching_ ? L"正在刷新…" : L"换一张必应背景");
}

void Application::ApplyWallpaper(bool userInitiated) {
    if (!match_.found) {
        const std::wstring error =
            match_.error.empty() ? L"未找到匹配图片" : match_.error;
        Logger::Instance().Error(L"应用壁纸失败：" + error);
        if (userInitiated) {
            MessageBoxW(hwnd_, error.c_str(), kWindowTitle,
                        MB_OK | MB_ICONWARNING);
        } else {
            ShowTrayBalloon(L"未应用壁纸", error, true);
        }
        return;
    }
    int screenWidth = 1920;
    int screenHeight = 1080;
    PrimaryScreenSize(screenWidth, screenHeight);
    auto image = renderer_.Render(config_, screenWidth, screenHeight, false);
    if (!image) {
        const std::wstring error = L"生成壁纸图像失败";
        Logger::Instance().Error(error);
        if (userInitiated) {
            MessageBoxW(hwnd_, error.c_str(), kWindowTitle,
                        MB_OK | MB_ICONERROR);
        }
        return;
    }
    std::wstring error;
    outputPath_ = MakeNewWallpaperOutputPath(cacheDirectory_).wstring();
    if (!SaveBmp(*image, outputPath_, error) ||
        !ApplyDesktopWallpaper(outputPath_, error)) {
        Logger::Instance().Error(error);
        if (userInitiated) {
            MessageBoxW(hwnd_, error.c_str(), kWindowTitle,
                        MB_OK | MB_ICONERROR);
        } else {
            ShowTrayBalloon(L"壁纸应用失败", error, true);
        }
        return;
    }
    statusMessage_ = L"已应用 " + FileNameOnly(match_.path) + L" · " +
                     FormatResolution(screenWidth, screenHeight);
    Logger::Instance().Info(L"已应用壁纸：" + match_.path + L"；输出：" +
                            outputPath_);
    CleanupCacheDirectory(cacheDirectory_, bingCachePath_);
    ShowTrayBalloon(L"壁纸已应用",
                    L"已匹配倒计时 " +
                        std::to_wstring(std::max(0, DaysUntilIsoDate(config_.targetDate))) +
                        L" 天的图片",
                    false);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void Application::ScheduleSave() {
    if (hwnd_) {
        SetTimer(hwnd_, kSaveTimer, 650, nullptr);
    }
}

void Application::SaveConfiguration() {
    if (hwnd_) {
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        RECT frameProbe{0, 0, 100, 100};
        const UINT windowDpi = GetWindowDpiCompat(hwnd_);
        if (GetWindowPlacement(hwnd_, &placement) &&
            AdjustWindowRectCompat(&frameProbe, WS_OVERLAPPEDWINDOW, FALSE, 0,
                                   windowDpi)) {
            const RECT& normal = placement.rcNormalPosition;
            const int frameWidth =
                (frameProbe.right - frameProbe.left) - 100;
            const int frameHeight =
                (frameProbe.bottom - frameProbe.top) - 100;
            const int clientWidth = std::max(
                1, static_cast<int>(normal.right - normal.left) - frameWidth);
            const int clientHeight = std::max(
                1, static_cast<int>(normal.bottom - normal.top) - frameHeight);
            config_.windowX = normal.left;
            config_.windowY = normal.top;
            config_.windowWidth = std::max(
                900, MulDiv(clientWidth, 96, static_cast<int>(windowDpi)));
            config_.windowHeight = std::max(
                700, MulDiv(clientHeight, 96, static_cast<int>(windowDpi)));
        }
    }
    std::wstring error;
    if (!wc::SaveConfig(config_, configPath_, error)) {
        Logger::Instance().Error(error);
    }
}

bool SetStartupRegistration(bool enabled, const std::wstring& executable,
                            std::wstring& error) {
    HKEY key = nullptr;
    const LSTATUS open = RegCreateKeyExW(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (open != ERROR_SUCCESS) {
        error = L"无法打开开机启动注册表项";
        return false;
    }
    LSTATUS result = ERROR_SUCCESS;
    if (enabled) {
        const std::wstring command = L"\"" + executable + L"\" --autostart";
        result = RegSetValueExW(
            key, kStartupRegistryValue, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(command.c_str()),
            static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(key, kStartupRegistryValue);
        if (result == ERROR_FILE_NOT_FOUND) {
            result = ERROR_SUCCESS;
        }
    }
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        error = enabled ? L"无法写入开机启动项" : L"无法移除开机启动项";
        return false;
    }
    return true;
}

void Application::SetAutoStart(bool enabled) {
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(
        nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    executable.resize(length);
    std::wstring error;
    if (!SetStartupRegistration(enabled, executable, error)) {
        Button_SetCheck(GetDlgItem(hwnd_, kAutoStart),
                        enabled ? BST_UNCHECKED : BST_CHECKED);
        Logger::Instance().Error(error);
        MessageBoxW(hwnd_, error.c_str(), kWindowTitle, MB_OK | MB_ICONERROR);
        return;
    }
    config_.autoStart = enabled;
    Logger::Instance().Info(enabled ? L"已启用开机启动" : L"已关闭开机启动");
    ScheduleSave();
}

void Application::AddTrayIcon() {
    if (trayAdded_) {
        return;
    }
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = kTrayId;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    icon.uCallbackMessage = kTrayMessage;
    icon.hIcon = icon_;
    wcscpy_s(icon.szTip, kWindowTitle);
    if (Shell_NotifyIconW(NIM_ADD, &icon)) {
        icon.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &icon);
        trayAdded_ = true;
    }
}

void Application::RemoveTrayIcon() {
    if (!trayAdded_) {
        return;
    }
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &icon);
    trayAdded_ = false;
}

void Application::ShowTrayBalloon(std::wstring_view title,
                                  std::wstring_view text, bool error) {
    if (!trayAdded_) {
        return;
    }
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = hwnd_;
    icon.uID = kTrayId;
    icon.uFlags = NIF_INFO;
    icon.dwInfoFlags = error ? NIIF_ERROR : NIIF_INFO;
    icon.uTimeout = 3500;
    wcsncpy_s(icon.szInfoTitle, std::wstring(title).c_str(), _TRUNCATE);
    wcsncpy_s(icon.szInfo, std::wstring(text).c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &icon);
}

void Application::ShowWindowFromTray() {
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd_);
    UpdateWindow(hwnd_);
}

void Application::HideToTray() {
    SaveConfiguration();
    ShowWindow(hwnd_, SW_HIDE);
}

void Application::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kMenuShow, L"显示设置");
    AppendMenuW(menu, MF_STRING, kMenuApply, L"立即应用壁纸");
    AppendMenuW(menu, MF_STRING | (config_.backgroundMode == BackgroundMode::Bing
                                      ? MF_ENABLED
                                      : MF_GRAYED),
                kMenuRefreshBing, L"换一张必应壁纸");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuAbout, L"关于");
    AppendMenuW(menu, MF_STRING, kMenuExit, L"退出");
    SetMenuDefaultItem(menu, kMenuShow, FALSE);

    POINT point{};
    GetCursorPos(&point);
    SetForegroundWindow(hwnd_);
    const UINT command = TrackPopupMenu(
        menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, point.x, point.y, 0,
        hwnd_, nullptr);
    DestroyMenu(menu);
    PostMessageW(hwnd_, WM_NULL, 0, 0);
    switch (command) {
    case kMenuShow:
        ShowWindowFromTray();
        break;
    case kMenuApply:
        ApplyWallpaper(true);
        break;
    case kMenuRefreshBing:
        RefreshBing(true);
        break;
    case kMenuAbout:
        ShowAbout();
        break;
    case kMenuExit:
        ExitApplication();
        break;
    default:
        break;
    }
}

void Application::ShowAbout() {
    const std::wstring message =
        std::wstring(L"倒计时壁纸\n\n版本：") + WC_APP_VERSION +
        L"\n作者：" + WC_APP_AUTHOR +
        L"\n\n按日期倒计时自动轮换桌面壁纸。\n"
        L"配置、日志和缓存分别保存在程序的 config、logs、cache 目录。";
    MessageBoxW(hwnd_, message.c_str(), L"关于倒计时壁纸",
                MB_OK | MB_ICONINFORMATION);
}

void Application::ExitApplication() {
    if (exiting_) {
        return;
    }
    exiting_ = true;
    DestroyWindow(hwnd_);
}

void Application::OnTimer(UINT_PTR id) {
    if (id == kPreviewTimer) {
        KillTimer(hwnd_, kPreviewTimer);
        InvalidatePreview();
    } else if (id == kSaveTimer) {
        KillTimer(hwnd_, kSaveTimer);
        SaveConfiguration();
    } else if (id == kDailyTimer) {
        static std::wstring lastCheckDate = CurrentDateIso();
        const auto today = CurrentDateIso();
        if (today != lastCheckDate) {
            lastCheckDate = today;
            Logger::Instance().Info(L"检测到本地日期变化，重新匹配并应用壁纸");
            UpdateMatch();
            if (config_.backgroundMode == BackgroundMode::Bing &&
                config_.bingDailyRefresh) {
                ResolveBackground(false, true);
            } else {
                ApplyWallpaper(false);
            }
        }
    }
}

void Application::OnCommand(WORD id, WORD notification, HWND /*control*/) {
    if (id == kTabRotation || id == kTabForeground || id == kTabBackground) {
        SelectTab(id - kTabRotation);
        return;
    }
    if (id == kApplyButton) {
        ApplyWallpaper(true);
        return;
    }
    if (id == kFolderBrowse) {
        BrowseFolder();
        return;
    }
    if (id == kBackgroundImage) {
        BrowseBackgroundImage();
        return;
    }
    if (id == kBackgroundColor) {
        ChooseBackgroundColor();
        return;
    }
    if (id == kShadowColor) {
        ChooseShadowColor();
        return;
    }
    if (id == kBingRefresh) {
        RefreshBing(false);
        return;
    }
    if (id == kBackgroundMode && notification == CBN_SELCHANGE) {
        SetBackgroundModeFromCombo();
        return;
    }
    if (notification != BN_CLICKED) {
        return;
    }
    if (id == kAutoStart) {
        SetAutoStart(Button_GetCheck(GetDlgItem(hwnd_, kAutoStart)) == BST_CHECKED);
    } else if (id == kReflection) {
        config_.reflection =
            Button_GetCheck(GetDlgItem(hwnd_, kReflection)) == BST_CHECKED;
        EnableWindow(GetDlgItem(hwnd_, kReflectionOpacitySlider),
                     config_.reflection);
        EnableWindow(GetDlgItem(hwnd_, kReflectionBlurSlider),
                     config_.reflection);
        InvalidatePreview();
        ScheduleSave();
    } else if (id == kBingDaily) {
        config_.bingDailyRefresh =
            Button_GetCheck(GetDlgItem(hwnd_, kBingDaily)) == BST_CHECKED;
        ScheduleSave();
        if (config_.backgroundMode == BackgroundMode::Bing &&
            config_.bingDailyRefresh && !IsCacheFromToday(bingCachePath_)) {
            StartBingFetch(false);
        }
    }
}

void Application::SetControlText(int id, const std::wstring& text) {
    SetWindowTextW(GetDlgItem(hwnd_, id), text.c_str());
}

std::wstring Application::GetControlText(int id) const {
    HWND control = GetDlgItem(hwnd_, id);
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(control, text.data(), length + 1);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

void Application::DrawButton(const DRAWITEMSTRUCT& item) {
    const int id = static_cast<int>(item.CtlID);
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    RECT rect = item.rcItem;
    HDC dc = item.hDC;
    FillRect(dc, &rect, panelBrush_);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(32, 42, 58));

    HBRUSH brush = nullptr;
    HPEN pen = nullptr;
    COLORREF fill = RGB(231, 237, 244);
    COLORREF outline = RGB(204, 215, 228);
    COLORREF text = RGB(36, 49, 67);
    if (id == kTabRotation || id == kTabForeground || id == kTabBackground) {
        const bool active = id - kTabRotation == activeTab_;
        fill = active ? RGB(52, 102, 214) : RGB(234, 239, 246);
        outline = active ? RGB(52, 102, 214) : RGB(216, 225, 235);
        text = active ? RGB(255, 255, 255) : RGB(54, 67, 86);
    } else if (id == kApplyButton) {
        fill = disabled ? RGB(166, 178, 191) : RGB(25, 149, 132);
        outline = fill;
        text = RGB(255, 255, 255);
    }
    if (selected) {
        fill = RGB(std::max(0, GetRValue(fill) - 16),
                   std::max(0, GetGValue(fill) - 16),
                   std::max(0, GetBValue(fill) - 16));
    }
    brush = CreateSolidBrush(fill);
    pen = CreatePen(PS_SOLID, 1, outline);
    const auto oldBrush = SelectObject(dc, brush);
    const auto oldPen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, Scale(12),
              Scale(12));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);

    wchar_t label[128]{};
    GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
    SetTextColor(dc, disabled ? RGB(130, 139, 150) : text);
    SetBkMode(dc, TRANSPARENT);
    if (id == kBackgroundColor || id == kShadowColor) {
        RECT swatch{rect.left + Scale(14),
                    rect.top + (rect.bottom - rect.top - Scale(20)) / 2,
                    rect.left + Scale(34),
                    rect.top + (rect.bottom - rect.top + Scale(20)) / 2};
        const std::uint32_t swatchColor =
            id == kBackgroundColor ? config_.backgroundColor : config_.shadowColor;
        HBRUSH colorBrush = CreateSolidBrush(RgbToColorRef(swatchColor));
        FillRect(dc, &swatch, colorBrush);
        DeleteObject(colorBrush);
        FrameRect(dc, &swatch, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        rect.left += Scale(42);
    }
    HFONT font = (id == kTabRotation || id == kTabForeground ||
                  id == kTabBackground || id == kApplyButton)
                     ? boldFont_
                     : uiFont_;
    const auto oldFont = SelectObject(dc, font);
    DrawTextW(dc, label, -1, &rect,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, oldFont);
}

void Application::InvalidatePreview() {
    previewCache_.reset();
    previewCacheWidth_ = 0;
    previewCacheHeight_ = 0;
    if (hwnd_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void Application::Paint() {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd_, &paint);
    RECT client{};
    GetClientRect(hwnd_, &client);

    HDC memory = CreateCompatibleDC(dc);
    HBITMAP bitmap =
        CreateCompatibleBitmap(dc, std::max(1L, client.right),
                               std::max(1L, client.bottom));
    const auto oldBitmap = SelectObject(memory, bitmap);

    RECT leftRect = client;
    leftRect.right = std::min(static_cast<int>(client.right), Scale(430));
    FillRect(memory, &leftRect, panelBrush_);
    RECT rightRect = client;
    rightRect.left = std::min(static_cast<int>(client.right), Scale(430));
    HBRUSH dark = CreateSolidBrush(RGB(22, 29, 41));
    FillRect(memory, &rightRect, dark);
    DeleteObject(dark);

    Gdiplus::Graphics graphics(memory);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    Gdiplus::FontFamily family(L"Microsoft YaHei UI");
    Gdiplus::Font title(&family, static_cast<Gdiplus::REAL>(Scale(24)),
                        Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font subtitle(&family, static_cast<Gdiplus::REAL>(Scale(13)),
                           Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush darkText(Color(255, 37, 49, 66));
    Gdiplus::SolidBrush mutedText(Color(255, 108, 121, 138));
    graphics.DrawString(
        L"倒计时壁纸", -1, &title,
        Gdiplus::PointF(static_cast<REAL>(Scale(24)),
                        static_cast<REAL>(Scale(18))),
        &darkText);
    const std::wstring subtitleText =
        std::wstring(L"按剩余天数轮换 · v") + WC_APP_VERSION;
    graphics.DrawString(subtitleText.c_str(), -1, &subtitle,
                        Gdiplus::PointF(static_cast<REAL>(Scale(25)),
                                        static_cast<REAL>(Scale(51))),
                        &mutedText);

    if (activeTab_ == 0) {
        DrawStatusCard(graphics);
    }
    PaintPreview(graphics, client);
    graphics.Flush();

    BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
    SelectObject(memory, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
    EndPaint(hwnd_, &paint);
}

void Application::DrawStatusCard(Gdiplus::Graphics& graphics) {
    const int left = Scale(24);
    const int top = Scale(370);
    const int width = Scale(382);
    const int height = Scale(108);
    Gdiplus::GraphicsPath cardPath;
    Gdiplus::RectF card(static_cast<REAL>(left), static_cast<REAL>(top),
                        static_cast<REAL>(width), static_cast<REAL>(height));
    const REAL radius = static_cast<REAL>(Scale(14));
    AddRoundedRectanglePath(cardPath, card, radius * 2);
    const bool error = !match_.found;
    Gdiplus::SolidBrush fill(error ? Color(255, 255, 244, 235)
                                   : Color(255, 234, 245, 243));
    Gdiplus::Pen border(error ? Color(255, 235, 205, 170)
                              : Color(255, 190, 224, 218),
                        1.0f);
    graphics.FillPath(&fill, &cardPath);
    graphics.DrawPath(&border, &cardPath);

    Gdiplus::FontFamily family(L"Microsoft YaHei UI");
    Gdiplus::Font heading(&family, static_cast<REAL>(Scale(22)),
                          Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font body(&family, static_cast<REAL>(Scale(13)),
                       Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    const int days = std::max(0, DaysUntilIsoDate(config_.targetDate));
    std::wstring headingText;
    if (lastTargetInPast_) {
        headingText = L"目标日期已过 · 按 0 天匹配";
    } else if (days == 0) {
        headingText = L"今天就是目标日期";
    } else {
        headingText = L"倒计时还剩 " + std::to_wstring(days) + L" 天";
    }
    std::wstring detail;
    if (match_.found) {
        detail = L"当前图片：" + TrimForStatus(FileNameOnly(match_.path), 34);
    } else {
        detail = TrimForStatus(match_.error, 34);
    }
    if (!statusMessage_.empty()) {
        detail = TrimForStatus(statusMessage_, 34);
    }
    Gdiplus::SolidBrush headingBrush(error ? Color(255, 157, 87, 46)
                                           : Color(255, 20, 109, 96));
    Gdiplus::SolidBrush detailBrush(Color(255, 66, 79, 96));
    graphics.DrawString(headingText.c_str(), -1, &heading,
                        Gdiplus::RectF(card.X + Scale(16), card.Y + Scale(12),
                                       card.Width - static_cast<REAL>(Scale(32)),
                                       static_cast<REAL>(Scale(34))),
                        nullptr, &headingBrush);
    Gdiplus::StringFormat trim;
    trim.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    trim.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    graphics.DrawString(detail.c_str(), -1, &body,
                        Gdiplus::RectF(card.X + Scale(16), card.Y + Scale(56),
                                       card.Width - static_cast<REAL>(Scale(32)),
                                       static_cast<REAL>(Scale(32))),
                        &trim, &detailBrush);
}

void Application::PaintPreview(Gdiplus::Graphics& graphics,
                               const RECT& /*client*/) {
    RECT outer = PreviewCardRect();
    if (outer.right <= outer.left || outer.bottom <= outer.top) {
        return;
    }
    Gdiplus::GraphicsPath cardPath;
    Gdiplus::RectF card(static_cast<REAL>(outer.left),
                        static_cast<REAL>(outer.top),
                        static_cast<REAL>(outer.right - outer.left),
                        static_cast<REAL>(outer.bottom - outer.top));
    const REAL diameter = static_cast<REAL>(Scale(28));
    AddRoundedRectanglePath(cardPath, card, diameter);
    Gdiplus::SolidBrush cardBrush(Color(255, 28, 37, 52));
    graphics.FillPath(&cardBrush, &cardPath);
    Gdiplus::Pen cardBorder(Color(255, 51, 64, 84), 1.0f);
    graphics.DrawPath(&cardBorder, &cardPath);

    int screenWidth = 1920;
    int screenHeight = 1080;
    PrimaryScreenSize(screenWidth, screenHeight);
    const int margin = Scale(20);
    const int availableWidth = std::max(
        64, static_cast<int>(outer.right - outer.left) - margin * 2);
    const int availableHeight = std::max(
        64, static_cast<int>(outer.bottom - outer.top) - margin * 2);
    const double screenRatio =
        static_cast<double>(screenWidth) / std::max(1, screenHeight);
    int imageWidth = availableWidth;
    int imageHeight = static_cast<int>(std::lround(imageWidth / screenRatio));
    if (imageHeight > availableHeight) {
        imageHeight = availableHeight;
        imageWidth = static_cast<int>(std::lround(imageHeight * screenRatio));
    }
    imageWidth = std::max(64, imageWidth);
    imageHeight = std::max(64, imageHeight);
    const int imageX = outer.left + (outer.right - outer.left - imageWidth) / 2;
    const int imageY = outer.top + (outer.bottom - outer.top - imageHeight) / 2;

    if (!previewCache_ || previewCacheWidth_ != imageWidth ||
        previewCacheHeight_ != imageHeight) {
        previewCache_ =
            renderer_.Render(config_, imageWidth, imageHeight, true);
        previewCacheWidth_ = imageWidth;
        previewCacheHeight_ = imageHeight;
    }
    if (previewCache_) {
        Gdiplus::GraphicsPath imagePath;
        Gdiplus::RectF imageRect(static_cast<REAL>(imageX),
                                 static_cast<REAL>(imageY),
                                 static_cast<REAL>(imageWidth),
                                 static_cast<REAL>(imageHeight));
        const REAL imageRadius = static_cast<REAL>(Scale(10));
        AddRoundedRectanglePath(imagePath, imageRect, imageRadius * 2);
        graphics.SetClip(&imagePath);
        graphics.DrawImage(previewCache_.get(), imageX, imageY, imageWidth,
                           imageHeight);
        graphics.ResetClip();
        Gdiplus::Pen imageBorder(Color(130, 255, 255, 255), 1.0f);
        graphics.DrawPath(&imageBorder, &imagePath);

        Gdiplus::FontFamily family(L"Microsoft YaHei UI");
        Gdiplus::Font badgeFont(&family, static_cast<REAL>(Scale(12)),
                                Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        const std::wstring badge =
            L"实时预览  ·  " + FormatResolution(screenWidth, screenHeight);
        Gdiplus::RectF badgeRect(static_cast<REAL>(imageX + Scale(14)),
                                 static_cast<REAL>(imageY + Scale(14)),
                                 static_cast<REAL>(Scale(250)),
                                 static_cast<REAL>(Scale(32)));
        Gdiplus::SolidBrush badgeBrush(Color(184, 9, 14, 23));
        graphics.FillRectangle(&badgeBrush, badgeRect);
        Gdiplus::SolidBrush badgeText(Color(255, 238, 244, 250));
        Gdiplus::StringFormat centered;
        centered.SetAlignment(Gdiplus::StringAlignmentCenter);
        centered.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        graphics.DrawString(badge.c_str(), -1, &badgeFont, badgeRect, &centered,
                            &badgeText);
    }
}

LRESULT CALLBACK Application::WindowProc(HWND hwnd, UINT message, WPARAM wParam,
                                         LPARAM lParam) {
    Application* self = reinterpret_cast<Application*>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<Application*>(create->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) {
        return self->HandleMessage(message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

LRESULT Application::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE:
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        Paint();
        return 0;
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED) {
            HideToTray();
        } else if (wParam != SIZE_MINIMIZED) {
            Layout();
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        RECT minimumWindow{0, 0, Scale(900), Scale(700)};
        AdjustWindowRectCompat(&minimumWindow, WS_OVERLAPPEDWINDOW, FALSE, 0,
                               dpi_);
        info->ptMinTrackSize.x = minimumWindow.right - minimumWindow.left;
        info->ptMinTrackSize.y = minimumWindow.bottom - minimumWindow.top;
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wParam);
        const auto* suggested = reinterpret_cast<RECT*>(lParam);
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        RecreateFonts();
        Layout();
        return 0;
    }
    case WM_EXITSIZEMOVE:
        SaveConfiguration();
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wParam), HIWORD(wParam),
                  reinterpret_cast<HWND>(lParam));
        return 0;
    case WM_HSCROLL:
        SyncConfigFromSliders();
        SetTimer(hwnd_, kPreviewTimer, 18, nullptr);
        return 0;
    case WM_NOTIFY:
        if (reinterpret_cast<NMHDR*>(lParam)->idFrom == kDatePicker &&
            reinterpret_cast<NMHDR*>(lParam)->code == DTN_DATETIMECHANGE) {
            const auto* change =
                reinterpret_cast<NMDATETIMECHANGE*>(lParam);
            if (change->dwFlags == GDT_VALID) {
                config_.targetDate =
                    FormatIsoDate(change->st.wYear, change->st.wMonth,
                                  change->st.wDay);
                UpdateMatch();
                ScheduleSave();
            }
        }
        return 0;
    case WM_DRAWITEM:
        DrawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    case WM_CTLCOLORSTATIC: {
        SetBkMode(reinterpret_cast<HDC>(wParam), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(54, 67, 84));
        return reinterpret_cast<LRESULT>(panelBrush_);
    }
    case WM_CTLCOLORBTN:
        return reinterpret_cast<LRESULT>(panelBrush_);
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        SetBkColor(reinterpret_cast<HDC>(wParam), RGB(255, 255, 255));
        SetTextColor(reinterpret_cast<HDC>(wParam), RGB(42, 53, 68));
        return reinterpret_cast<LRESULT>(editBrush_);
    }
    case kTrayMessage: {
        const UINT event = LOWORD(lParam);
        if (event == WM_LBUTTONUP || event == NIN_SELECT ||
            event == NIN_KEYSELECT || event == WM_RBUTTONUP ||
            event == WM_CONTEXTMENU) {
            ShowTrayMenu();
        }
        return 0;
    }
    case kBingCompleteMessage:
        OnBingComplete(reinterpret_cast<BingThreadMessage*>(lParam));
        return 0;
    case kActivateMessage:
        ShowWindowFromTray();
        return 0;
    case WM_TIMER:
        OnTimer(wParam);
        return 0;
    case WM_CLOSE:
        HideToTray();
        return 0;
    case WM_DESTROY: {
        KillTimer(hwnd_, kDailyTimer);
        RemoveTrayIcon();
        SaveConfiguration();
        if (bingThread_.joinable()) {
            bingThread_.join();
        }
        MSG pending{};
        while (PeekMessageW(&pending, hwnd_, kBingCompleteMessage,
                            kBingCompleteMessage, PM_REMOVE)) {
            delete reinterpret_cast<BingThreadMessage*>(pending.lParam);
        }
        if (panelBrush_) {
            DeleteObject(panelBrush_);
            panelBrush_ = nullptr;
        }
        if (editBrush_) {
            DeleteObject(editBrush_);
            editBrush_ = nullptr;
        }
        if (uiFont_) {
            DeleteObject(uiFont_);
        }
        if (smallFont_) {
            DeleteObject(smallFont_);
        }
        if (boldFont_) {
            DeleteObject(boldFont_);
        }
        if (titleFont_) {
            DeleteObject(titleFont_);
        }
        PostQuitMessage(0);
        return 0;
    }
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd_, message, wParam, lParam);
}

int Application::Run(bool startHidden) {
    if (!InitializePaths()) {
        return 1;
    }
    config_ = LoadConfig(configPath_);
    if (!CreateMainWindow(startHidden)) {
        if (hwnd_) {
            DestroyWindow(hwnd_);
        }
        return 1;
    }
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

} // namespace

int RunApplication(HINSTANCE instance, bool startHidden) {
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_WIN95_CLASSES | ICC_DATE_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&controls);
    EnableDpiAwarenessCompat();
    SetCurrentProcessExplicitAppUserModelID(L"WallpaperController.Desktop");

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (!mutex) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND existing = FindWindowW(kWindowClass, nullptr)) {
            PostMessageW(existing, kActivateMessage, 0, 0);
        }
        CloseHandle(mutex);
        return 0;
    }

    Application application(instance);
    const int result = application.Run(startHidden);
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return result;
}

} // namespace wc
