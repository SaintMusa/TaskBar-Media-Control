// TaskbarMedia: a media widget that lives on the Windows 11 taskbar.
//
// A small translucent box is attached as a child window of the taskbar
// (no injection, no hooks into Explorer) in the empty space left of the
// centered icons, and shows what's playing. Everything is event-driven:
// no polling timers, apart from a once-a-day update check that can be
// turned off.

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <memory>
#include <utility>
#include <vector>
#include "app_info.h"
#include "hotkey.h"
#include "media_watcher.h"
#include "placement.h"
#include "popup.h"
#include "settings.h"
#include "settings_window.h"
#include "taskbar_watcher.h"
#include "updater.h"
#include "volume.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t kControllerClass[] = L"TaskbarMedia.Controller";
constexpr wchar_t kWidgetClass[] = L"TaskbarMedia.Widget";

enum : UINT {
    WM_APP_GEOMETRY = WM_APP + 1, // watcher has fresh geometry
    WM_APP_TASKBAR_CHANGED,       // UIA says the layout moved; re-read soon
    WM_APP_MEDIA,                 // what's playing changed
    WM_APP_APPBAR,                // shell notifications (full screen apps)
    WM_APP_UPDATE,                // an update check ended; lParam is an UpdateResult*
};
enum : UINT_PTR {
    kTimerRelayout = 1,
    kTimerAttachRetry,
    kTimerProgress,
    kTimerIdleHide,
    kTimerWheelRest,
    kTimerMarquee,
    kTimerSettingsReload,
    kTimerFlash,
    kTimerFade,
    kTimerNoMedia,
    kTimerUpdateCheck,
};
enum : UINT {
    kCmdExit = 1,
    kCmdOpenApp,
    kCmdShuffle,
    kCmdRepeatOff,
    kCmdRepeatOne,
    kCmdRepeatAll,
    kCmdIgnoreApp,
    kCmdPinApp,
    kCmdUnpin,
    kCmdPreferMusic,
    kCmdPreferNonBrowsers,
    kCmdStayVisible,
    kCmdStartWithWindows,
    kCmdOpenSettings,
    kCmdSettings,
    kCmdUpdateAvailable,
    kCmdCheckUpdates,
    kCmdSwitchFirst = 1000,   // + index into MediaInfo::sessions
    kCmdUnignoreFirst = 2000, // + index into Settings::ignoredApps
};

constexpr UINT kRelayoutDelayMs = 120; // coalesces bursts while icons animate
constexpr UINT kAttachRetryMs = 1000;  // only while Explorer is (re)starting
constexpr int kMaxSettleReads = 12;    // ~1.5 s of re-reading while the icons move
constexpr UINT kWheelRestMs = 300;     // wheel quiet this long = the scroll gesture ended
constexpr UINT kSettingsSettleMs = 200; // editors save in several writes; reload once after
constexpr UINT kFlashMs = 1500;         // how long volume or seek feedback shows
constexpr UINT kNoMediaGraceMs = 3000;  // a new session this soon counts as the same media carrying on
constexpr float kVolumeStep = 0.05f;    // per wheel notch
constexpr int64_t kSeekStepMs = 5000;   // per wheel notch
constexpr ULONGLONG kFadeMs = 220;      // cross-fade between tracks
constexpr ULONGLONG kPopupReopenGuardMs = 300;
constexpr UINT kFadeFrameMs = 15;       // only while a fade is running
constexpr UINT kFirstUpdateCheckMs = 10 * 1000;           // after start, once the network is likely up
constexpr UINT kUpdateCheckIntervalMs = 24 * 60 * 60 * 1000; // then once a day
constexpr size_t kMaxNotesShown = 800;                    // release notes in the update message
constexpr int kPreferredWidth = 300;   // all sizes in DIPs (96 DPI pixels)
constexpr int kMinWidth = 160;
constexpr int kMargin = 8;
constexpr int kVerticalInset = 4;
constexpr int kCornerRadius = 6;
constexpr int kInnerPadding = 4;       // box edge to art and buttons
constexpr int kGap = 8;                // art to text, text to buttons
constexpr int kButtonWidth = 28;
constexpr int kSwitchButtonWidth = 16; // the small "more apps" chevron
constexpr int kArtRadius = 4;
constexpr int kSeekbarThickness = 3;
constexpr UINT kMarqueePauseMs = 2000; // long text rests this long at each end
constexpr int kMarqueeSpeed = 30;      // DIPs per second
constexpr UINT kMarqueeFrameMs = 33;   // ~30 fps, only while text is actually moving
constexpr int kMarqueeFade = 12;       // DIPs of fade where text runs past the edge
constexpr float kTitleFontSize = 12.0f;
constexpr float kArtistFontSize = 11.0f;
constexpr float kIconFontSize = 14.0f;
constexpr float kSwitchIconFontSize = 10.0f;

// Segoe Fluent Icons code points.
constexpr wchar_t kGlyphPrevious = 0xE892;
constexpr wchar_t kGlyphNext = 0xE893;
constexpr wchar_t kGlyphPlay = 0xE768;
constexpr wchar_t kGlyphPause = 0xE769;
constexpr wchar_t kGlyphMusic = 0xE8D6;

constexpr wchar_t kGlyphSwitchApp = 0xE76C; // chevron, like Windows' own media flyout

// kButtonSwitchApp only exists while two or more apps have media.
enum Button { kButtonPrevious, kButtonPlayPause, kButtonNext, kButtonSwitchApp, kButtonCount, kNoButton = -1 };
constexpr int kPressedBody = 100; // g.pressed value while the widget is held down outside its buttons

struct WidgetLayout {
    D2D1_RECT_F art;
    D2D1_RECT_F text;
    D2D1_RECT_F buttons[kButtonCount];
    D2D1_RECT_F seekbar;
};

// A line of text too long for its space, found while drawing.
struct OverflowLine {
    std::wstring text;
    ComPtr<IDWriteTextLayout> layout;
    D2D1_RECT_F rect;
    D2D1_COLOR_F color;
    float width;
};

// That line rendered once into its own pixels. Scrolling then only copies
// pixels at a new offset: no text layout or Direct2D work per frame.
struct Marquee {
    std::vector<uint32_t> pixels; // premultiplied BGRA, stripW x stripH
    int stripW = 0;
    int stripH = 0;
    RECT view{};    // where it shows inside the widget
    int travel = 0; // how far it slides: stripW minus the view's width
};

enum class Redraw {
    Full,    // something real changed: redraw everything
    Seekbar, // the bar moved a pixel: reuse the static parts
    Marquee, // long text slid: reuse everything, just move the text strips
};

struct State {
    HINSTANCE instance = nullptr;
    HWND controller = nullptr;
    HWND widget = nullptr;
    HWND taskbar = nullptr;
    UINT taskbarCreatedMsg = 0;
    TaskbarWatcher watcher;
    MediaWatcher media;
    MediaInfo nowPlaying;

    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1DCRenderTarget> target;
    ComPtr<IDWriteTextFormat> titleFormat;
    ComPtr<IDWriteTextFormat> artistFormat;
    ComPtr<IDWriteTextFormat> iconFormat;
    ComPtr<IDWriteTextFormat> smallIconFormat; // the switch chevron
    UINT textFormatDpi = 0;
    ComPtr<ID2D1Bitmap> artBitmap;           // nowPlaying.art, uploaded for drawing
    std::shared_ptr<const MediaArt> artBitmapSource;
    ComPtr<ID2D1Bitmap> iconBitmap;          // nowPlaying.appIcon, uploaded for drawing
    std::shared_ptr<const MediaArt> iconBitmapSource;

    int hovered = kNoButton;
    int pressed = kNoButton;
    bool trackingMouse = false;
    bool wheelGesture = false; // a scroll is in progress and has already switched
    std::wstring flashText;    // shown on the artist line briefly, e.g. "Volume 45%"
    std::wstring volumeAppId;  // app whose exe volumeExe is
    std::wstring volumeExe;    // its audio exe, looked up once per app
    HWND tooltip = nullptr;
    bool tipShown = false;

    bool fits = false;       // the taskbar has room for us
    bool fullscreen = false; // a full screen app or game is in front
    bool idleHidden = false; // media has been paused for settings.hideAfterPausedSeconds
    bool noMediaPending = false; // the last app's media ended; kTimerNoMedia is running

    // Update check. A newer release, once found, stays offered in the menu.
    bool updateChecking = false;   // a check is running on its own thread
    bool updateAsked = false;      // the user asked; say what the running check finds
    bool updateMessageOpen = false; // one update message at a time
    std::wstring updateVersion;    // the newer release's tag, empty if none found
    std::wstring updatePageUrl;
    std::wstring updateNotes;
    std::wstring updateOffered;    // the tag already offered unasked, so a daily check doesn't repeat it
    bool filterJustChanged = false; // hiding an app is a choice, so it takes effect at once
    Settings settings;

    HDC memDC = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ oldBitmap = nullptr;
    void* dibBits = nullptr;
    SIZE bitmapSize{};
    std::vector<BYTE> staticPixels; // last full draw minus the seekbar and scrolling text
    std::vector<BYTE> basePixels;   // staticPixels plus the seekbar
    std::vector<OverflowLine> overflowing;
    std::vector<Marquee> marquees;
    std::wstring marqueeKey;        // the scrolling texts; a change restarts the cycle
    ULONGLONG marqueeStart = 0;
    bool marqueeRunning = false;
    ComPtr<ID2D1RoundedRectangleGeometry> boxClip;
    D2D1_SIZE_F boxClipSize{};
    ComPtr<ID2D1Layer> clipLayer;
    size_t presentedBytes = 0;      // size of the frame on screen; 0 = the bitmap was recreated since

    // Track-change cross-fade: from the frame that was on screen to the new one.
    bool fadeNext = false;          // the next full redraw should fade in
    bool fading = false;
    ULONGLONG fadeStart = 0;
    std::vector<BYTE> fadeFrom, fadeTo;

    std::array<LONG, 5> geoSignature{}; // what the last taskbar read found, to tell when it has settled
    int geoSettleReads = 0;             // reads in a row that found something new
    RECT placed{}; // widget rect, relative to the taskbar
    UINT dpi = 96;
    bool lightTheme = false;

    FILE* log = nullptr;
    unsigned layoutEvents = 0;
    unsigned renders = 0;        // for measuring: count and time spent drawing
    unsigned seekbarRenders = 0; // the cheap seekbar-only kind
    unsigned marqueeRenders = 0; // the cheapest: scrolling text frames
    int64_t drawTicks = 0;       // Direct2D, QueryPerformanceCounter units
    int64_t seekbarTicks = 0;
    int64_t marqueeTicks = 0;
    int64_t presentTicks = 0;    // UpdateLayeredWindow
} g;

void Log(const wchar_t* format, ...) {
    if (!g.log) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fwprintf(g.log, L"%02u:%02u:%02u.%03u  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, format);
    vfwprintf(g.log, format, args);
    va_end(args);
    fputwc(L'\n', g.log);
    fflush(g.log);
}

void OpenLog() {
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;
    wchar_t* dot = wcsrchr(path, L'.');
    if (!dot) return;
    wcscpy_s(dot, MAX_PATH - (dot - path), L".log");
    g.log = _wfsopen(path, L"w, ccs=UTF-8", _SH_DENYNO); // readable while we run
}

int Scale(int dip) { return MulDiv(dip, static_cast<int>(g.dpi), 96); }

// Same clock and units as the media timeline's report times.
int64_t NowFileTime() {
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    return (static_cast<int64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

bool ReadLightTheme() {
    DWORD value = 0, size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return value != 0;
}

// ---------------------------------------------------------------------------
// Drawing: Direct2D in software mode into a DIB, handed to the window with
// UpdateLayeredWindow for per-pixel alpha. No GPU device, no swap chain.

void FreeBitmap() {
    if (g.memDC) {
        if (g.oldBitmap) SelectObject(g.memDC, g.oldBitmap);
        DeleteDC(g.memDC);
    }
    if (g.bitmap) DeleteObject(g.bitmap);
    g.memDC = nullptr;
    g.bitmap = nullptr;
    g.oldBitmap = nullptr;
    g.dibBits = nullptr;
    g.bitmapSize = {};
    g.presentedBytes = 0;
    g.staticPixels.clear();
}

bool EnsureBitmap(SIZE size) {
    if (g.bitmap && g.bitmapSize.cx == size.cx && g.bitmapSize.cy == size.cy) return true;
    FreeBitmap();
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size.cx;
    info.bmiHeader.biHeight = -size.cy; // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    g.memDC = CreateCompatibleDC(nullptr);
    g.bitmap = CreateDIBSection(g.memDC, &info, DIB_RGB_COLORS, &g.dibBits, nullptr, 0);
    if (!g.memDC || !g.bitmap) {
        FreeBitmap();
        return false;
    }
    g.oldBitmap = SelectObject(g.memDC, g.bitmap);
    g.bitmapSize = size;
    return true;
}

// One line of left-aligned text that ends in "…" when it doesn't fit.
ComPtr<IDWriteTextFormat> CreateLineFormat(DWRITE_FONT_WEIGHT weight, float sizeDip) {
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(g.dwrite->CreateTextFormat(L"Segoe UI Variable Text", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                          DWRITE_FONT_STRETCH_NORMAL, sizeDip * g.dpi / 96.0f, L"", &format))) {
        return nullptr;
    }
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(g.dwrite->CreateEllipsisTrimmingSign(format.Get(), &ellipsis))) {
        DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        format->SetTrimming(&trimming, ellipsis.Get());
    }
    return format;
}

// Segoe Fluent Icons glyphs, centered in their box.
ComPtr<IDWriteTextFormat> CreateIconFormat(float sizeDip) {
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(g.dwrite->CreateTextFormat(L"Segoe Fluent Icons", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                          sizeDip * g.dpi / 96.0f, L"", &format))) {
        return nullptr;
    }
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return format;
}

bool EnsureGraphics() {
    if (!g.d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g.d2d.GetAddressOf()))) return false;
    if (!g.dwrite && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                reinterpret_cast<IUnknown**>(g.dwrite.GetAddressOf())))) {
        return false;
    }
    if (!g.target) {
        // 96 DPI so one DIP is one pixel; we scale sizes ourselves from g.dpi.
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(g.d2d->CreateDCRenderTarget(&props, &g.target))) return false;
        // ClearType needs an opaque background; grayscale works on transparent pixels.
        g.target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    if (!g.titleFormat || !g.artistFormat || !g.iconFormat || !g.smallIconFormat || g.textFormatDpi != g.dpi) {
        g.titleFormat = CreateLineFormat(DWRITE_FONT_WEIGHT_SEMI_BOLD, kTitleFontSize);
        g.artistFormat = CreateLineFormat(DWRITE_FONT_WEIGHT_NORMAL, kArtistFontSize);
        g.iconFormat = CreateIconFormat(kIconFontSize);
        g.smallIconFormat = CreateIconFormat(kSwitchIconFontSize);
        if (!g.titleFormat || !g.artistFormat || !g.iconFormat || !g.smallIconFormat) return false;
        g.textFormatDpi = g.dpi;
    }
    return true;
}

// Art on the left, the buttons on the right, text in between. The switch-app
// button takes room from the text only while there's another app to switch to.
WidgetLayout ComputeLayout(float w, float h) {
    const float pad = static_cast<float>(Scale(kInnerPadding));
    const float gap = static_cast<float>(Scale(kGap));
    const bool hasSwitch = g.nowPlaying.sessionCount > 1;
    const int shown = hasSwitch ? kButtonCount : kButtonSwitchApp;
    auto widthOf = [](int button) {
        return static_cast<float>(Scale(button == kButtonSwitchApp ? kSwitchButtonWidth : kButtonWidth));
    };
    float total = 0;
    for (int i = 0; i < shown; ++i) total += widthOf(i);
    WidgetLayout layout{};
    layout.art = D2D1::RectF(pad, pad, pad + (h - 2 * pad), h - pad);
    float x = w - pad - total;
    for (int i = 0; i < shown; ++i) {
        layout.buttons[i] = D2D1::RectF(x, pad, x + widthOf(i), h - pad);
        x += widthOf(i);
    }
    layout.text = D2D1::RectF(layout.art.right + gap, 0, layout.buttons[0].left - gap / 2, h);
    // Full width along the bottom edge; DrawSeekbar clips it to the rounded corners.
    const float thickness = static_cast<float>(Scale(kSeekbarThickness));
    layout.seekbar = D2D1::RectF(0, h - thickness, w, h);
    return layout;
}

bool ButtonEnabled(int button) {
    switch (button) {
    case kButtonPrevious: return g.nowPlaying.canPrevious;
    case kButtonPlayPause: return g.nowPlaying.canPlayPause;
    case kButtonNext: return g.nowPlaying.canNext;
    case kButtonSwitchApp: return g.nowPlaying.sessionCount > 1;
    }
    return false;
}

int HitButton(POINT pt) {
    const float w = static_cast<float>(g.placed.right - g.placed.left);
    const float h = static_cast<float>(g.placed.bottom - g.placed.top);
    WidgetLayout layout = ComputeLayout(w, h);
    for (int i = 0; i < kButtonCount; ++i) {
        const auto& r = layout.buttons[i];
        if (pt.x >= r.left && pt.x < r.right && pt.y >= r.top && pt.y < r.bottom) return i;
    }
    return kNoButton;
}

// Uploads an image to a Direct2D bitmap once, when it changes (new track or app).
// uploadedFrom keeps the image alive: a freed image's address could be reused by
// the next cover, which would then look unchanged.
ID2D1Bitmap* Uploaded(const std::shared_ptr<const MediaArt>& image, ComPtr<ID2D1Bitmap>& bitmap,
                      std::shared_ptr<const MediaArt>& uploadedFrom) {
    if (image != uploadedFrom) {
        bitmap.Reset();
        uploadedFrom = image;
        if (image) {
            auto props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            g.target->CreateBitmap(D2D1::SizeU(image->size, image->size), image->pixels.data(), image->size * 4,
                                   props, &bitmap);
        }
    }
    return bitmap.Get();
}

ID2D1Bitmap* ArtBitmap() { return Uploaded(g.nowPlaying.art, g.artBitmap, g.artBitmapSource); }
ID2D1Bitmap* IconBitmap() { return Uploaded(g.nowPlaying.appIcon, g.iconBitmap, g.iconBitmapSource); }

D2D1_COLOR_F InkAt(float alpha) {
    return g.lightTheme ? D2D1::ColorF(0, 0, 0, alpha) : D2D1::ColorF(1, 1, 1, alpha);
}

// Draws a line of text that fits. One that doesn't is left out and queued in
// g.overflowing, to be drawn as a scrolling strip instead.
void DrawLine(const std::wstring& text, IDWriteTextFormat* format, D2D1_RECT_F rect, ID2D1SolidColorBrush* ink) {
    ComPtr<IDWriteTextLayout> layout;
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(g.dwrite->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, 100000.0f,
                                          rect.bottom - rect.top, &layout)) ||
        FAILED(layout->GetMetrics(&metrics))) {
        return;
    }
    if (metrics.width <= rect.right - rect.left) {
        g.target->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), ink, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        return;
    }
    g.overflowing.push_back({text, layout, rect, ink->GetColor(), metrics.width});
}

// Box, art, text and buttons: everything except the seekbar.
void DrawStatic(const WidgetLayout& layout, float w, float h) {
    const MediaInfo& media = g.nowPlaying;
    // Paused media is drawn dimmer so the state reads at a glance.
    const float textAlpha = media.playing ? 0.92f : 0.6f;
    ComPtr<ID2D1SolidColorBrush> fill, border, titleInk, artistInk, paint;
    g.target->CreateSolidColorBrush(InkAt(PopupIsOpen() ? 0.14f : 0.08f), &fill); // "selected" while open
    g.target->CreateSolidColorBrush(InkAt(0.12f), &border);
    g.target->CreateSolidColorBrush(InkAt(textAlpha), &titleInk);
    g.target->CreateSolidColorBrush(InkAt(textAlpha * 0.7f), &artistInk);
    g.target->CreateSolidColorBrush(InkAt(1.0f), &paint); // recolored per use

    g.target->Clear(D2D1::ColorF(0, 0, 0, 0));
    const float radius = static_cast<float>(Scale(kCornerRadius));
    auto box = D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), radius, radius);
    g.target->FillRoundedRectangle(box, fill.Get());
    g.target->DrawRoundedRectangle(box, border.Get(), 1.0f);

    // Cover art with rounded corners, or a music note when the app sends none.
    const float artRadius = static_cast<float>(Scale(kArtRadius));
    const auto artBox = D2D1::RoundedRect(layout.art, artRadius, artRadius);
    ComPtr<ID2D1BitmapBrush> artBrush;
    if (ID2D1Bitmap* bitmap = ArtBitmap(); bitmap && SUCCEEDED(g.target->CreateBitmapBrush(bitmap, &artBrush))) {
        const float side = layout.art.right - layout.art.left;
        const auto source = bitmap->GetSize();
        artBrush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        artBrush->SetTransform(D2D1::Matrix3x2F::Scale(side / source.width, side / source.height) *
                               D2D1::Matrix3x2F::Translation(layout.art.left, layout.art.top));
        artBrush->SetOpacity(media.playing ? 1.0f : 0.7f);
        g.target->FillRoundedRectangle(artBox, artBrush.Get());
    } else {
        g.target->FillRoundedRectangle(artBox, fill.Get());
        g.target->DrawTextW(&kGlyphMusic, 1, g.iconFormat.Get(), layout.art, artistInk.Get());
    }

    // The playing app's icon as a badge on the art's bottom-right corner, in its
    // own shape (round for Spotify, rounded square for Helium), like Windows' media flyout.
    if (ID2D1Bitmap* icon = IconBitmap()) {
        const auto size = icon->GetSize();
        const auto badge = D2D1::RectF(layout.art.right - size.width, layout.art.bottom - size.height,
                                       layout.art.right, layout.art.bottom);
        g.target->DrawBitmap(icon, badge, media.playing ? 1.0f : 0.7f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    const std::wstring title = media.appId.empty() ? L"Nothing playing"
                               : media.title.empty() ? L"Untitled"
                                                     : media.title;
    // Right after Ctrl+ or Shift+scroll, the artist line briefly shows the volume or position.
    const std::wstring artist = g.flashText.empty() ? media.artist : g.flashText;
    const auto& text = layout.text;
    g.overflowing.clear();
    if (artist.empty()) {
        DrawLine(title, g.titleFormat.Get(), text, titleInk.Get());
    } else {
        DrawLine(title, g.titleFormat.Get(), D2D1::RectF(text.left, h * 0.08f, text.right, h * 0.54f), titleInk.Get());
        DrawLine(artist, g.artistFormat.Get(), D2D1::RectF(text.left, h * 0.5f, text.right, h * 0.92f),
                 artistInk.Get());
    }

    // Buttons: a soft highlight on hover, dimmer while pressed, faint when the app disallows them.
    const wchar_t glyphs[kButtonCount] = {kGlyphPrevious, media.playing ? kGlyphPause : kGlyphPlay, kGlyphNext,
                                          kGlyphSwitchApp};
    const float buttonRadius = static_cast<float>(Scale(kArtRadius));
    for (int i = 0; i < kButtonCount; ++i) {
        if (i == kButtonSwitchApp && media.sessionCount < 2) continue;
        const bool enabled = ButtonEnabled(i);
        const bool isPressed = enabled && g.pressed == i;
        if (enabled && g.hovered == i) {
            paint->SetColor(InkAt(isPressed ? 0.05f : 0.09f));
            g.target->FillRoundedRectangle(D2D1::RoundedRect(layout.buttons[i], buttonRadius, buttonRadius),
                                           paint.Get());
        }
        paint->SetColor(InkAt(!enabled ? 0.3f : isPressed ? 0.7f : 0.92f));
        IDWriteTextFormat* format = i == kButtonSwitchApp ? g.smallIconFormat.Get() : g.iconFormat.Get();
        g.target->DrawTextW(&glyphs[i], 1, format, layout.buttons[i], paint.Get());
    }
}

// The filled part of the seekbar: the cover's main color when it has one,
// kept saturated enough to read as a color and bright (dark mode) or deep
// (light mode) enough to stand out from the taskbar. Otherwise plain ink.
D2D1_COLOR_F SeekbarColor(const MediaInfo& media) {
    const float alpha = media.playing ? 1.0f : 0.65f;
    if (!g.settings.artColorSeekbar || !media.hasAccent) return InkAt(alpha);
    const float s = std::clamp(media.accentSaturation * 1.1f, 0.45f, 0.85f);
    const float v = g.lightTheme ? 0.55f : 0.95f;
    const float h = media.accentHue / 60.0f;
    const float c = v * s, x = c * (1 - std::abs(std::fmod(h, 2.0f) - 1)), m = v - c;
    float r = 0, gr = 0, b = 0;
    switch (static_cast<int>(h) % 6) {
    case 0: r = c, gr = x; break;
    case 1: r = x, gr = c; break;
    case 2: gr = c, b = x; break;
    case 3: gr = x, b = c; break;
    case 4: r = x, b = c; break;
    default: r = c, b = x; break;
    }
    return D2D1::ColorF(r + m, gr + m, b + m, alpha);
}

// Seekbar along the bottom edge, clipped to the box's rounded outline so its
// ends follow the corner curves. Display only. The filled part is at full
// brightness so it reads at a glance against the faint track.
void DrawSeekbar(const WidgetLayout& layout, float w, float h) {
    const MediaInfo& media = g.nowPlaying;
    if (!media.hasTimeline) return;
    if (!g.boxClip || g.boxClipSize.width != w || g.boxClipSize.height != h) {
        const float radius = static_cast<float>(Scale(kCornerRadius));
        g.boxClip.Reset();
        g.d2d->CreateRoundedRectangleGeometry(D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), radius, radius),
                                              &g.boxClip);
        g.boxClipSize = D2D1::SizeF(w, h);
    }
    if (!g.clipLayer) g.target->CreateLayer(&g.clipLayer);
    ComPtr<ID2D1SolidColorBrush> paint;
    g.target->CreateSolidColorBrush(InkAt(0.18f), &paint);
    if (!g.boxClip || !g.clipLayer || !paint) return;

    g.target->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), g.boxClip.Get()), g.clipLayer.Get());
    const auto& track = layout.seekbar;
    g.target->FillRectangle(track, paint.Get());
    auto filled = track;
    const float progress = static_cast<float>(media.PositionAt(NowFileTime())) / media.durationMs;
    filled.right = track.left + (track.right - track.left) * progress;
    paint->SetColor(SeekbarColor(media));
    g.target->FillRectangle(filled, paint.Get());
    g.target->PopLayer();
}

// Renders each overflowing line once into its own strip of pixels.
void BuildMarquees() {
    std::wstring key;
    for (const auto& line : g.overflowing) key += line.text + L'\n';
    if (key != g.marqueeKey) {
        g.marqueeKey = key;
        g.marqueeStart = GetTickCount64(); // new text starts from the beginning
    }
    g.marquees.clear();
    for (const auto& line : g.overflowing) {
        Marquee m;
        m.view = {static_cast<LONG>(std::ceil(line.rect.left)), static_cast<LONG>(std::floor(line.rect.top)),
                  static_cast<LONG>(std::floor(line.rect.right)), static_cast<LONG>(std::ceil(line.rect.bottom))};
        m.stripW = static_cast<int>(std::ceil(line.width)) + 2;
        m.stripH = m.view.bottom - m.view.top;
        m.travel = m.stripW - (m.view.right - m.view.left);
        if (m.stripH <= 0 || m.travel <= 0) continue;

        BITMAPINFO info{};
        info.bmiHeader = {sizeof(info.bmiHeader), m.stripW, -m.stripH, 1, 32, BI_RGB};
        void* bits = nullptr;
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP strip = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = strip ? SelectObject(dc, strip) : nullptr;
        RECT bounds{0, 0, m.stripW, m.stripH};
        ComPtr<ID2D1SolidColorBrush> ink;
        if (strip && SUCCEEDED(g.target->BindDC(dc, &bounds)) &&
            SUCCEEDED(g.target->CreateSolidColorBrush(line.color, &ink))) {
            g.target->BeginDraw();
            g.target->Clear(D2D1::ColorF(0, 0, 0, 0));
            g.target->DrawTextLayout(D2D1::Point2F(0, line.rect.top - m.view.top), line.layout.Get(), ink.Get());
            if (SUCCEEDED(g.target->EndDraw())) {
                GdiFlush();
                const auto* px = static_cast<const uint32_t*>(bits);
                m.pixels.assign(px, px + static_cast<size_t>(m.stripW) * m.stripH);
                g.marquees.push_back(std::move(m));
            }
        }
        if (old) SelectObject(dc, old);
        if (strip) DeleteObject(strip);
        DeleteDC(dc);
    }
}

// Back and forth: rest, slide to the end, rest, slide back. Also reports how
// long until the next frame is needed (0 = it's sliding, so draw soon).
int MarqueeOffset(const Marquee& m, ULONGLONG elapsed, ULONGLONG* wait) {
    const double pxPerMs = Scale(kMarqueeSpeed) / 1000.0;
    const ULONGLONG slide = static_cast<ULONGLONG>(m.travel / pxPerMs);
    ULONGLONG t = elapsed % (2 * (kMarqueePauseMs + slide));
    *wait = 0;
    if (t < kMarqueePauseMs) {
        *wait = kMarqueePauseMs - t;
        return 0;
    }
    t -= kMarqueePauseMs;
    if (t < slide) return static_cast<int>(t * pxPerMs);
    t -= slide;
    if (t < kMarqueePauseMs) {
        *wait = kMarqueePauseMs - t;
        return m.travel;
    }
    t -= kMarqueePauseMs;
    return m.travel - static_cast<int>(t * pxPerMs);
}

// Premultiplied "source over destination" for one BGRA pixel.
uint32_t Over(uint32_t s, uint32_t d) {
    const uint32_t keep = 255 - (s >> 24);
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        const uint32_t c = ((s >> shift) & 255) + (((d >> shift) & 255) * keep + 127) / 255;
        out |= std::min<uint32_t>(c, 255) << shift;
    }
    return out;
}

uint32_t Faded(uint32_t s, int coverage /* 0..256 */) {
    uint32_t out = 0;
    for (int shift = 0; shift < 32; shift += 8) out |= (((s >> shift) & 255) * coverage >> 8) << shift;
    return out;
}

// Copies each strip into the frame at its current offset, fading the edge
// where the text continues out of view.
void BlendMarquees() {
    auto* frame = static_cast<uint32_t*>(g.dibBits);
    const int stride = g.bitmapSize.cx;
    const int fade = std::max(1, Scale(kMarqueeFade));
    const ULONGLONG elapsed = GetTickCount64() - g.marqueeStart;
    for (const auto& m : g.marquees) {
        ULONGLONG wait;
        const int offset = g.marqueeRunning ? MarqueeOffset(m, elapsed, &wait) : 0;
        const int viewW = m.view.right - m.view.left;
        for (int y = 0; y < m.stripH; ++y) {
            const int fy = m.view.top + y;
            if (fy < 0 || fy >= g.bitmapSize.cy) continue;
            for (int x = 0; x < viewW && x + offset < m.stripW; ++x) {
                uint32_t s = m.pixels[static_cast<size_t>(y) * m.stripW + x + offset];
                if (!s) continue;
                int coverage = 256;
                if (offset > 0 && x < fade) coverage = coverage * x / fade;
                if (offset < m.travel && x >= viewW - fade) coverage = coverage * (viewW - 1 - x) / fade;
                if (coverage < 256) s = Faded(s, coverage);
                uint32_t& d = frame[static_cast<size_t>(fy) * stride + m.view.left + x];
                d = Over(s, d);
            }
        }
    }
}

// Ticks only while long text is actually sliding; during the rests at each
// end it sleeps until the next slide. Stopped while paused, hidden or full screen.
void ScheduleMarquee() {
    KillTimer(g.controller, kTimerMarquee);
    const bool run = g.widget && IsWindowVisible(g.widget) && g.nowPlaying.playing && !g.fullscreen &&
                     !g.marquees.empty();
    if (!run) {
        g.marqueeRunning = false;
        return;
    }
    if (!g.marqueeRunning) {
        g.marqueeRunning = true;
        g.marqueeStart = GetTickCount64();
    }
    ULONGLONG next = ~0ULL;
    const ULONGLONG elapsed = GetTickCount64() - g.marqueeStart;
    for (const auto& m : g.marquees) {
        ULONGLONG wait;
        MarqueeOffset(m, elapsed, &wait);
        next = std::min(next, wait == 0 ? kMarqueeFrameMs : wait);
    }
    SetTimer(g.controller, kTimerMarquee, static_cast<UINT>(std::max<ULONGLONG>(next, kMarqueeFrameMs)), nullptr);
}

// Hands the bitmap to Windows as the widget's new look.
void Present() {
    POINT source{0, 0};
    SIZE size = g.bitmapSize;
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(g.widget, nullptr, nullptr, &size, g.memDC, &source, 0, &blend, ULW_ALPHA)) {
        Log(L"UpdateLayeredWindow failed: %lu", GetLastError());
    }
    g.presentedBytes = static_cast<size_t>(size.cx) * size.cy * 4;
}

// Windows' "Animation effects" setting.
bool AnimationsEnabled() {
    BOOL enabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
    return enabled != FALSE;
}

void StopFade() {
    if (g.fading) KillTimer(g.controller, kTimerFade);
    g.fading = false;
}

// One step of the cross-fade: a straight blend of the two frames' pixels,
// eased so it starts and ends gently.
void FadeTick() {
    const size_t bytes = g.fadeTo.size();
    auto* bits = static_cast<BYTE*>(g.dibBits);
    if (!g.fading || !g.widget || !bits || g.fadeFrom.size() != bytes ||
        bytes != static_cast<size_t>(g.bitmapSize.cx) * g.bitmapSize.cy * 4) {
        StopFade();
        return;
    }
    double t = static_cast<double>(GetTickCount64() - g.fadeStart) / kFadeMs;
    if (t >= 1) {
        memcpy(bits, g.fadeTo.data(), bytes);
        Present();
        StopFade();
        ScheduleMarquee();
        return;
    }
    t = t * t * (3 - 2 * t);
    const int weight = static_cast<int>(t * 256);
    for (size_t i = 0; i < bytes; ++i) {
        const int from = g.fadeFrom[i];
        bits[i] = static_cast<BYTE>(from + (((g.fadeTo[i] - from) * weight) >> 8));
    }
    Present();
}

// Draws and presents the widget, reusing as much of the last frame as `what`
// allows: the static parts are kept, then the seekbar on top of them.
void Render(Redraw what = Redraw::Full) {
    if (!g.widget || !IsWindowVisible(g.widget)) return;
    SIZE size{g.placed.right - g.placed.left, g.placed.bottom - g.placed.top};
    if (size.cx <= 0 || size.cy <= 0 || !EnsureGraphics() || !EnsureBitmap(size)) return;
    LARGE_INTEGER t0, t1, t2;
    QueryPerformanceCounter(&t0);

    RECT bounds{0, 0, size.cx, size.cy};
    const float w = static_cast<float>(size.cx), h = static_cast<float>(size.cy);
    const WidgetLayout layout = ComputeLayout(w, h);
    const size_t bytes = static_cast<size_t>(size.cx) * size.cy * 4;
    auto* bits = static_cast<BYTE*>(g.dibBits);
    if (g.staticPixels.size() != bytes) what = Redraw::Full;
    // A fade in progress owns the screen: small updates wait for it, and a
    // full redraw (say, hovering a button) ends it on the spot.
    if (g.fading) {
        if (what != Redraw::Full) return;
        StopFade();
    }
    // The bitmap still holds what's on screen, which is where a fade starts from.
    const bool startFade = g.fadeNext && what == Redraw::Full && g.presentedBytes == bytes && AnimationsEnabled();
    g.fadeNext = false;
    if (startFade) g.fadeFrom.assign(bits, bits + bytes);
    if (what == Redraw::Marquee && g.basePixels.size() != bytes) what = Redraw::Seekbar;
    const Redraw measured = what;

    HRESULT hr = S_OK;
    if (what == Redraw::Full) {
        if (FAILED(g.target->BindDC(g.memDC, &bounds))) return;
        g.target->BeginDraw();
        DrawStatic(layout, w, h);
        hr = g.target->EndDraw();
        GdiFlush();
        g.staticPixels.assign(bits, bits + bytes);
        if (SUCCEEDED(hr)) BuildMarquees(); // borrows the render target, so rebind below
    } else if (what == Redraw::Seekbar) {
        memcpy(bits, g.staticPixels.data(), bytes);
    }
    if (SUCCEEDED(hr) && what != Redraw::Marquee) {
        if (g.nowPlaying.hasTimeline && SUCCEEDED(g.target->BindDC(g.memDC, &bounds))) {
            g.target->BeginDraw();
            DrawSeekbar(layout, w, h);
            hr = g.target->EndDraw();
            GdiFlush();
        }
        g.basePixels.assign(bits, bits + bytes);
    } else if (what == Redraw::Marquee) {
        memcpy(bits, g.basePixels.data(), bytes);
    }
    if (hr == D2DERR_RECREATE_TARGET) {
        // These belong to the target; rebuild them on the next draw.
        g.target.Reset();
        g.clipLayer.Reset();
        g.artBitmap.Reset();
        g.artBitmapSource = nullptr;
        g.iconBitmap.Reset();
        g.iconBitmapSource = nullptr;
        g.staticPixels.clear();
        g.basePixels.clear();
        return;
    }
    BlendMarquees();
    if (startFade) {
        // Keep the old frame up; FadeTick blends it into this new one.
        g.fadeTo.assign(bits, bits + bytes);
        memcpy(bits, g.fadeFrom.data(), bytes);
        g.fading = true;
        g.fadeStart = GetTickCount64();
        SetTimer(g.controller, kTimerFade, kFadeFrameMs, nullptr);
    }

    QueryPerformanceCounter(&t1);
    Present();
    QueryPerformanceCounter(&t2);
    const int64_t spent = t1.QuadPart - t0.QuadPart;
    switch (measured) {
    case Redraw::Full: ++g.renders, g.drawTicks += spent; break;
    case Redraw::Seekbar: ++g.seekbarRenders, g.seekbarTicks += spent; break;
    case Redraw::Marquee: ++g.marqueeRenders, g.marqueeTicks += spent; break;
    }
    g.presentTicks += t2.QuadPart - t1.QuadPart;
    if (measured != Redraw::Marquee) ScheduleMarquee();
}

void OnMarqueeTick() {
    Render(Redraw::Marquee);
    ScheduleMarquee();
}

// ---------------------------------------------------------------------------
// Attaching to the taskbar and laying out.

void CreateTooltip(); // with the menu code below
void UpdateTooltip();
void ShowTooltip();
void HideTooltip();

void ScheduleRelayout() { SetTimer(g.controller, kTimerRelayout, kRelayoutDelayMs, nullptr); }

void Detach() {
    if (g.tooltip) DestroyWindow(g.tooltip);
    g.tooltip = nullptr;
    g.tipShown = false;
    if (g.widget && IsWindow(g.widget)) DestroyWindow(g.widget);
    g.widget = nullptr;
    g.taskbar = nullptr;
    g.placed = {};
    g.fits = false;
}

void Attach() {
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!taskbar) {
        Log(L"Taskbar not found yet, retrying");
        SetTimer(g.controller, kTimerAttachRetry, kAttachRetryMs, nullptr);
        return;
    }
    if (g.widget && IsWindow(g.widget) && GetParent(g.widget) == taskbar) {
        g.watcher.Refresh(taskbar);
        return;
    }
    Detach();

    // A plain child of the taskbar window. Explorer keeps it in place, shows and
    // hides it with the taskbar, and destroys it if Explorer exits.
    g.widget = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, kWidgetClass, L"TaskbarMedia",
                               WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1, taskbar, nullptr, g.instance, nullptr);
    if (!g.widget) {
        Log(L"CreateWindowEx on taskbar failed: %lu, retrying", GetLastError());
        SetTimer(g.controller, kTimerAttachRetry, kAttachRetryMs, nullptr);
        return;
    }
    g.taskbar = taskbar;
    g.dpi = GetDpiForWindow(taskbar);
    CreateTooltip();
    Log(L"Attached to taskbar %p at %u DPI", taskbar, g.dpi);
    g.watcher.Refresh(taskbar);
}

// The seekbar's only cost: one redraw each time the filled part grows by a
// whole pixel (about every 1-2 s for a song), and only while it can be seen
// moving. Paused, hidden, full screen or live stream: no timer at all.
void ScheduleProgress() {
    KillTimer(g.controller, kTimerProgress);
    const MediaInfo& m = g.nowPlaying;
    if (!g.widget || !IsWindowVisible(g.widget) || g.fullscreen || !m.playing || !m.hasTimeline ||
        m.durationMs <= 0) {
        return;
    }

    const float w = static_cast<float>(g.placed.right - g.placed.left);
    const float h = static_cast<float>(g.placed.bottom - g.placed.top);
    const WidgetLayout layout = ComputeLayout(w, h);
    const double barPx = layout.seekbar.right - layout.seekbar.left;
    if (barPx < 1) return;

    const double position = static_cast<double>(m.PositionAt(NowFileTime()));
    const double nextPixelAt = (std::floor(position * barPx / m.durationMs) + 1) * m.durationMs / barPx;
    const double delayMs = (nextPixelAt - position) / m.rate;
    SetTimer(g.controller, kTimerProgress, static_cast<UINT>(std::clamp(delayMs + 1, 100.0, 60000.0)), nullptr);
}

// ABN_FULLSCREENAPP also fires for screen overlays and the desktop, so check
// that the front window really covers the taskbar's monitor.
bool ForegroundCoversTaskbar() {
    HWND front = GetForegroundWindow();
    RECT frontRect;
    MONITORINFO monitor{sizeof(monitor)};
    if (!front || !g.taskbar || !GetWindowRect(front, &frontRect) ||
        !GetMonitorInfoW(MonitorFromWindow(g.taskbar, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
        return false;
    }
    return frontRect.left <= monitor.rcMonitor.left && frontRect.top <= monitor.rcMonitor.top &&
           frontRect.right >= monitor.rcMonitor.right && frontRect.bottom >= monitor.rcMonitor.bottom;
}

// Shown only when there is media, it hasn't been paused for long, and there's
// room on the taskbar. A real full screen app covers the taskbar and us with
// it, so that case only stops the seekbar timer (see ScheduleProgress).
void UpdateVisibility() {
    if (!g.widget) return;
    const wchar_t* hiddenBecause = !g.fits                     ? L"no room"
                                   : g.nowPlaying.appId.empty() ? L"no media"
                                   : g.idleHidden               ? L"paused for a while"
                                                                : nullptr;
    const bool show = hiddenBecause == nullptr;
    if (show != (IsWindowVisible(g.widget) != FALSE)) {
        ShowWindow(g.widget, show ? SW_SHOWNA : SW_HIDE);
        Log(show ? L"Shown" : L"Hidden: %s", hiddenBecause);
        if (show) Render();
    }
    ScheduleProgress();
    ScheduleMarquee();
}

// Free space: left of the icons when they're centered, otherwise right of them,
// or the side the user chose (see ChoosePlacement).
void ApplyGeometry() {
    TaskbarGeometry geo = g.watcher.Latest();
    if (!g.widget || geo.taskbar != g.taskbar) return;
    if (IsRectEmpty(&geo.startButton)) {
        Log(L"Start button not found");
        g.fits = false;
        UpdateVisibility();
        return;
    }

    // Icons glide to their new places when the alignment changes or apps open, and
    // Windows doesn't always say when they land, so a read mid-glide is stale. Read
    // again until two reads in a row agree (or give up, so a taskbar that never
    // sits still can't keep us reading forever).
    const std::array<LONG, 5> signature{geo.startButton.left, geo.icons.left, geo.icons.right,
                                        geo.rightObstacleLeft, geo.widgetsButton.left};
    if (signature != g.geoSignature) {
        g.geoSignature = signature;
        if (g.geoSettleReads < kMaxSettleReads) {
            ++g.geoSettleReads;
            ScheduleRelayout();
            return;
        }
    } else {
        g.geoSettleReads = 0;
    }

    const RECT& bar = geo.taskbarRect;
    PlacementInput input;
    input.barLeft = bar.left;
    input.barRight = bar.right;
    input.startLeft = geo.startButton.left;
    input.hasWidgetsButton = !IsRectEmpty(&geo.widgetsButton);
    input.widgetsLeft = geo.widgetsButton.left;
    input.widgetsRight = geo.widgetsButton.right;
    input.hasIcons = !IsRectEmpty(&geo.icons);
    input.iconsRight = geo.icons.right;
    input.rightObstacleLeft = geo.rightObstacleLeft;
    input.margin = Scale(kMargin);
    input.preferredWidth = Scale(kPreferredWidth);
    input.minWidth = Scale(kMinWidth);
    input.side = g.settings.position == WidgetPosition::Left    ? PlacementSide::Left
                 : g.settings.position == WidgetPosition::Right ? PlacementSide::Right
                                                                : PlacementSide::Auto;
    input.offset = Scale(static_cast<int>(g.settings.offset));
    static LONG loggedIconsRight = -1, loggedObstacle = -1;
    if (geo.icons.right != loggedIconsRight || geo.rightObstacleLeft != loggedObstacle) {
        loggedIconsRight = geo.icons.right;
        loggedObstacle = geo.rightObstacleLeft;
        Log(L"Icons end at x=%ld; next thing on the right starts at x=%ld", geo.icons.right,
            geo.rightObstacleLeft);
    }
    const Placement place = ChoosePlacement(input);
    if (!place.fits) {
        Log(L"Only %d px free on the taskbar", place.available);
        g.fits = false;
        UpdateVisibility();
        return;
    }
    const int width = place.width;
    const int available = place.available;

    int barHeight = bar.bottom - bar.top;
    int height = barHeight - 2 * Scale(kVerticalInset);
    RECT next{place.left - bar.left, (barHeight - height) / 2, 0, 0};
    next.right = next.left + width;
    next.bottom = next.top + height;

    // Decode cover art at exactly the size it's drawn.
    g.media.SetArtSize(static_cast<UINT>(height - 2 * Scale(kInnerPadding)));

    g.fits = true;
    if (!EqualRect(&next, &g.placed)) {
        g.placed = next;
        SetWindowPos(g.widget, HWND_TOP, next.left, next.top, width, height, SWP_NOACTIVATE);
        Log(L"Placed %s at x=%ld w=%d h=%d (free %d px, Start at %ld)",
            place.rightOfIcons ? L"right of the icons" : L"left of the icons", next.left, width, height, available,
            geo.startButton.left);
        Render();
    }
    UpdateVisibility();
}

// An appbar that reserves no space: the documented way to hear when an app
// goes full screen (ABN_FULLSCREENAPP), instead of polling for it.
void RegisterAppBar() {
    APPBARDATA data{sizeof(data)};
    data.hWnd = g.controller;
    data.uCallbackMessage = WM_APP_APPBAR;
    SHAppBarMessage(ABM_NEW, &data);
}

void UnregisterAppBar() {
    APPBARDATA data{sizeof(data)};
    data.hWnd = g.controller;
    SHAppBarMessage(ABM_REMOVE, &data);
}

void ApplyLatestMedia() {
    const MediaInfo previous = g.nowPlaying;
    g.nowPlaying = g.media.Latest();
    const MediaInfo& m = g.nowPlaying;
    if (m.appId.empty()) ClosePopup(); // nothing left for it to show
    if (m.appId != previous.appId || m.title != previous.title || m.playing != previous.playing) {
        Log(L"Media: [%s] %s — %s (%s%s)", m.appId.c_str(), m.title.c_str(), m.artist.c_str(),
            m.playing ? L"playing" : L"paused", m.hasTimeline ? L", has timeline" : L"");
    }
    // Paused for a while hides the widget (unless the settings say stay);
    // playing brings it straight back.
    if (m.playing || g.settings.stayVisibleWhenPaused) {
        KillTimer(g.controller, kTimerIdleHide);
        g.idleHidden = false;
    } else if (!g.idleHidden && (previous.playing || m.appId != previous.appId)) {
        SetTimer(g.controller, kTimerIdleHide, g.settings.hideAfterPausedSeconds * 1000, nullptr);
    }
    UpdateVisibility();
    UpdateTooltip();
    PopupRefresh();
    // A different track (or app) cross-fades in, if the widget was already showing one.
    g.fadeNext = IsWindowVisible(g.widget) && !previous.appId.empty() &&
                 (m.appId != previous.appId || m.title != previous.title || m.art != previous.art);

    // Apps like Spotify re-report their position every few seconds; when that's
    // all that changed, only the seekbar needs drawing.
    MediaInfo sameTimeline = m;
    sameTimeline.positionMs = previous.positionMs;
    sameTimeline.reportedAt = previous.reportedAt;
    Render(sameTimeline == previous ? Redraw::Seekbar : Redraw::Full);
}

// Browsers drop their media session while the next video loads, then make a
// new one. Waiting a moment before accepting "no media" keeps the widget from
// vanishing in between, and the next track cross-fades in as usual.
void OnMediaChanged() {
    const bool mediaEnded = g.media.Latest().appId.empty() && !g.nowPlaying.appId.empty();
    if (mediaEnded && !g.filterJustChanged) {
        if (!g.noMediaPending) {
            g.noMediaPending = true;
            SetTimer(g.controller, kTimerNoMedia, kNoMediaGraceMs, nullptr);
        }
        return;
    }
    g.filterJustChanged = false;
    KillTimer(g.controller, kTimerNoMedia);
    g.noMediaPending = false;
    ApplyLatestMedia();
}

// ---------------------------------------------------------------------------
// Global hotkeys, registered with Windows (no keyboard hook), so they cost
// nothing until pressed and work whichever app is in front.

enum : int { kHotkeyPlayPause = 1, kHotkeyNext, kHotkeyPrevious, kHotkeySwitchApp };

void UnregisterHotkeys() {
    for (int id : {kHotkeyPlayPause, kHotkeyNext, kHotkeyPrevious, kHotkeySwitchApp}) UnregisterHotKey(g.controller, id);
}

void RegisterHotkeys() {
    const std::pair<int, const std::wstring*> hotkeys[] = {
        {kHotkeyPlayPause, &g.settings.hotkeyPlayPause},
        {kHotkeyNext, &g.settings.hotkeyNext},
        {kHotkeyPrevious, &g.settings.hotkeyPrevious},
        {kHotkeySwitchApp, &g.settings.hotkeySwitchApp},
    };
    for (const auto& [id, text] : hotkeys) {
        UnregisterHotKey(g.controller, id);
        if (text->empty()) continue;
        UINT modifiers, key;
        if (!ParseHotkey(*text, modifiers, key)) {
            Log(L"Hotkey \"%s\" isn't understood; use e.g. Ctrl+Alt+Up", text->c_str());
        } else if (!RegisterHotKey(g.controller, id, modifiers | MOD_NOREPEAT, key)) {
            Log(L"Hotkey %s is already used by another app", text->c_str());
        }
    }
}

void OnHotkey(int id) {
    switch (id) {
    case kHotkeyPlayPause: g.media.Send(MediaCommand::PlayPause); break;
    case kHotkeyNext: g.media.Send(MediaCommand::Next); break;
    case kHotkeyPrevious: g.media.Send(MediaCommand::Previous); break;
    case kHotkeySwitchApp: g.media.SwitchSession(+1); break;
    }
}

AppFilter FilterFrom(const Settings& s) {
    return {s.ignoredApps, s.pinnedApp, s.musicApps, s.browsers, s.preferMusicApps, s.preferNonBrowsers};
}

// Takes new settings (from the menu or an edit of the file) into effect.
// ---------------------------------------------------------------------------
// Update check (see updater.h). Like TrafficMonitor: tell the user and open
// the release page; they download the new version themselves.

void CheckForUpdates(bool asked) {
    if (asked) g.updateAsked = true;
    if (g.updateChecking) return; // the running check will answer this request too
    g.updateChecking = true;
    StartUpdateCheck(g.controller, WM_APP_UPDATE);
}

// Starts the timer for the next automatic check, or stops it when they're off.
void ScheduleUpdateCheck(UINT delayMs) {
    if (g.settings.checkForUpdates) {
        SetTimer(g.controller, kTimerUpdateCheck, delayMs, nullptr);
    } else {
        KillTimer(g.controller, kTimerUpdateCheck);
    }
}

void OpenUpdatePage() {
    const std::wstring& url = g.updatePageUrl.empty() ? std::wstring(ReleasesPageUrl()) : g.updatePageUrl;
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// A message box from the app. Its loop keeps the widget running meanwhile.
int UpdateMessage(const std::wstring& text, UINT type) {
    g.updateMessageOpen = true;
    const int answer = MessageBoxW(nullptr, text.c_str(), L"TaskbarMedia", type | MB_SETFOREGROUND);
    g.updateMessageOpen = false;
    return answer;
}

void OfferUpdate() {
    if (g.updateMessageOpen) return;
    std::wstring text = L"A new version of TaskbarMedia is available: " + g.updateVersion + L"\n(you have " +
                        CurrentVersion() + L")";
    if (!g.updateNotes.empty()) {
        std::wstring notes = g.updateNotes.substr(0, kMaxNotesShown);
        if (notes.size() < g.updateNotes.size()) notes += L"...";
        text += L"\n\nWhat's new:\n" + notes;
    }
    text += L"\n\nOpen the download page?";
    if (UpdateMessage(text, MB_YESNO | MB_ICONINFORMATION) == IDYES) OpenUpdatePage();
}

void OnUpdateResult(std::unique_ptr<UpdateResult> result) {
    g.updateChecking = false;
    const bool asked = std::exchange(g.updateAsked, false);
    const std::wstring current = CurrentVersion();
    switch (result->status) {
    case UpdateResult::Status::Available:
        Log(L"Update check: %s is available (this is %s)", result->version.c_str(), current.c_str());
        g.updateVersion = result->version;
        g.updatePageUrl = result->pageUrl;
        g.updateNotes = result->notes;
        if (asked || g.updateOffered != g.updateVersion) {
            g.updateOffered = g.updateVersion;
            OfferUpdate();
        }
        return;
    case UpdateResult::Status::UpToDate:
        Log(L"Update check: up to date (latest release %s, this is %s)", result->version.c_str(), current.c_str());
        g.updateVersion.clear();
        if (asked && !g.updateMessageOpen) {
            UpdateMessage(L"You have the latest version of TaskbarMedia (" + current + L").", MB_OK | MB_ICONINFORMATION);
        }
        return;
    case UpdateResult::Status::NoRelease:
        Log(L"Update check: no release published yet");
        if (asked && !g.updateMessageOpen) {
            UpdateMessage(L"No release of TaskbarMedia has been published yet. You have version " + current + L".",
                          MB_OK | MB_ICONINFORMATION);
        }
        return;
    case UpdateResult::Status::Failed:
        Log(L"Update check failed: %s", result->error.c_str());
        if (asked && !g.updateMessageOpen) {
            UpdateMessage(L"Couldn't check for updates.\n\n" + result->error, MB_OK | MB_ICONWARNING);
        }
        return;
    }
}

void ApplySettings(const Settings& next) {
    const bool updateCheckChanged = next.checkForUpdates != g.settings.checkForUpdates;
    const bool positionChanged = next.position != g.settings.position || next.offset != g.settings.offset;
    const bool filterChanged = next.ignoredApps != g.settings.ignoredApps || next.pinnedApp != g.settings.pinnedApp ||
                               next.musicApps != g.settings.musicApps ||
                               next.browsers != g.settings.browsers ||
                               next.preferMusicApps != g.settings.preferMusicApps ||
                               next.preferNonBrowsers != g.settings.preferNonBrowsers;
    const bool hotkeysChanged = next.hotkeyPlayPause != g.settings.hotkeyPlayPause ||
                                next.hotkeyNext != g.settings.hotkeyNext ||
                                next.hotkeyPrevious != g.settings.hotkeyPrevious ||
                                next.hotkeySwitchApp != g.settings.hotkeySwitchApp;
    g.settings = next;
    if (filterChanged) {
        g.filterJustChanged = true;
        g.media.SetFilter(FilterFrom(g.settings));
    }
    if (hotkeysChanged) RegisterHotkeys();
    if (updateCheckChanged) ScheduleUpdateCheck(kFirstUpdateCheckMs); // or stop, when turned off
    if (positionChanged) ApplyGeometry(); // the taskbar hasn't moved, so its last reading still holds
    if (g.settings.stayVisibleWhenPaused) {
        KillTimer(g.controller, kTimerIdleHide);
        g.idleHidden = false;
    } else if (!g.nowPlaying.playing && !g.idleHidden && !g.nowPlaying.appId.empty()) {
        SetTimer(g.controller, kTimerIdleHide, g.settings.hideAfterPausedSeconds * 1000, nullptr);
    }
    UpdateVisibility();
    SettingsWindowRefresh(); // an edit of the file shows in the window too
}

void OpenSettingsFile() {
    ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + SettingsPath() + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

void OpenSettings() {
    SettingsHost host;
    host.get = [] { return g.settings; };
    host.apply = [](const Settings& next) {
        SaveSettings(next);
        ApplySettings(next);
    };
    host.lightTheme = [] { return g.lightTheme; };
    host.openFile = [] { OpenSettingsFile(); };
    host.checkForUpdates = [] { CheckForUpdates(true); };
    host.pauseHotkeys = [](bool paused) {
        if (paused) {
            UnregisterHotkeys();
        } else {
            RegisterHotkeys();
        }
    };
    OpenSettingsWindow(g.instance, g.dpi, std::move(host));
}

// Clicking the widget opens the pop-up player above it, or closes it. A click
// on the widget while the pop-up is open first takes focus from the pop-up,
// which closes it; that same click mustn't reopen it a moment later.
void SeekToMs(int64_t positionMs); // with the scroll handling below
void ShowMenu();                   // with the menu code below

void TogglePopup() {
    if (PopupIsOpen()) {
        ClosePopup();
        return;
    }
    if (GetTickCount64() - PopupClosedAt() < kPopupReopenGuardMs) return;
    if (g.fullscreen) return; // never over a full screen game or video
    HideTooltip();
    PopupPlacement placement;
    GetWindowRect(g.widget, &placement.anchor);
    GetWindowRect(g.taskbar, &placement.taskbar);
    placement.dpi = g.dpi;
    placement.lightTheme = g.lightTheme;
    PopupHost host;
    host.media = []() -> const MediaInfo& { return g.nowPlaying; };
    host.accent = [] { return SeekbarColor(g.nowPlaying); };
    host.send = [](MediaCommand command) { g.media.Send(command); };
    host.seek = [](int64_t positionMs) { SeekToMs(positionMs); };
    host.openApp = [] { ActivateApp(g.nowPlaying.appId); };
    host.pick = [](const std::wstring& appId) { g.media.ShowSession(appId); };
    host.options = [] { OpenSettings(); };
    host.closed = [] {
        g.media.SetLargeArtSize(0); // the big cover isn't kept around
        Render();                   // drop the widget's "open" look
    };
    g.media.SetLargeArtSize(PopupArtSize(g.dpi));
    OpenPopup(g.instance, g.controller, placement, std::move(host));
    Render(); // the widget looks selected while its pop-up is open
}

// Briefly shows a line of feedback in place of the artist.
void Flash(const std::wstring& text) {
    g.flashText = text;
    SetTimer(g.controller, kTimerFlash, kFlashMs, nullptr);
    Render();
}

// Ctrl+scroll: the playing app's own volume, 5% per notch, shown on the
// artist line for a moment.
void ChangeVolume(int wheelDelta) {
    const std::wstring& appId = g.nowPlaying.appId;
    if (appId.empty()) return;
    if (appId != g.volumeAppId || g.volumeExe.empty()) { // empty: no window to ask last time
        g.volumeAppId = appId;
        g.volumeExe = AppExeName(appId);
    }
    const float step = kVolumeStep * wheelDelta / WHEEL_DELTA;
    const auto level = ChangeAppVolume(g.volumeExe, step);
    Flash(level ? L"Volume " + std::to_wstring(std::lround(*level * 100)) + L"%" : L"No volume control for this app");
}

std::wstring FormatTime(int64_t ms) {
    const int64_t total = ms / 1000;
    wchar_t text[32];
    if (total >= 3600) {
        swprintf_s(text, L"%lld:%02lld:%02lld", total / 3600, total / 60 % 60, total % 60);
    } else {
        swprintf_s(text, L"%lld:%02lld", total / 60, total % 60);
    }
    return text;
}

// Moves the bar there at once; the app's own timeline report confirms it a
// moment later. Used by Shift+scroll and the pop-up's seekbar.
void SeekToMs(int64_t positionMs) {
    MediaInfo& m = g.nowPlaying;
    if (!m.canSeek || !m.hasTimeline) return;
    m.positionMs = std::clamp<int64_t>(positionMs, 0, m.durationMs);
    m.reportedAt = NowFileTime();
    g.media.SeekTo(m.positionMs);
    Render(Redraw::Seekbar);
    PopupRefresh();
}

// Shift+scroll: jump 5 s per notch, for apps that allow seeking. The bar moves
// at once; the app's own timeline report confirms it a moment later.
void Seek(int wheelDelta) {
    MediaInfo& m = g.nowPlaying;
    if (m.appId.empty()) return;
    if (!m.canSeek || !m.hasTimeline) {
        Flash(L"This app doesn't allow seeking");
        return;
    }
    const int64_t target = std::clamp<int64_t>(m.PositionAt(NowFileTime()) + kSeekStepMs * wheelDelta / WHEEL_DELTA,
                                               0, m.durationMs);
    SeekToMs(target);
    Flash(FormatTime(target) + L" / " + FormatTime(m.durationMs));
}

// Hovering shows the full title, artist and app, since long lines scroll or get cut.
void UpdateTooltip() {
    if (!g.tooltip || !g.widget) return;
    const MediaInfo& m = g.nowPlaying;
    std::wstring tip = m.title;
    if (!m.artist.empty()) tip += L"\n" + m.artist;
    if (!m.appName.empty()) tip += L"\n" + m.appName;
    TTTOOLINFOW tool{sizeof(tool)};
    tool.hwnd = g.widget;
    tool.uId = reinterpret_cast<UINT_PTR>(g.widget);
    tool.lpszText = tip.data();
    SendMessageW(g.tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
}

void CreateTooltip() {
    g.tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, g.controller, nullptr,
                                g.instance, nullptr);
    if (!g.tooltip) return;
    TTTOOLINFOW tool{sizeof(tool)};
    // A tracking tooltip that we show and place ourselves: an ordinary one
    // never activates for a window living inside Explorer's taskbar.
    tool.uFlags = TTF_IDISHWND | TTF_TRACK | TTF_ABSOLUTE;
    tool.hwnd = g.widget;
    tool.uId = reinterpret_cast<UINT_PTR>(g.widget);
    tool.lpszText = const_cast<wchar_t*>(L"");
    SendMessageW(g.tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    SendMessageW(g.tooltip, TTM_SETMAXTIPWIDTH, 0, Scale(400)); // allows the line breaks
    UpdateTooltip();
}

// Shows the tooltip just above the widget, left-aligned with it.
void ShowTooltip() {
    // The pop-up shows everything the tooltip would, so it stays out of the way.
    if (!g.tooltip || !g.widget || g.tipShown || g.nowPlaying.title.empty() || PopupIsOpen()) return;
    TTTOOLINFOW tool{sizeof(tool)};
    tool.hwnd = g.widget;
    tool.uId = reinterpret_cast<UINT_PTR>(g.widget);
    RECT widget;
    GetWindowRect(g.widget, &widget);
    SendMessageW(g.tooltip, TTM_TRACKPOSITION, 0, MAKELPARAM(widget.left, widget.top));
    SendMessageW(g.tooltip, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&tool));
    const DWORD bubble = static_cast<DWORD>(SendMessageW(g.tooltip, TTM_GETBUBBLESIZE, 0, reinterpret_cast<LPARAM>(&tool)));
    const int y = widget.top - HIWORD(bubble) - Scale(6);
    SendMessageW(g.tooltip, TTM_TRACKPOSITION, 0, MAKELPARAM(widget.left, y));
    g.tipShown = true;
}

void HideTooltip() {
    if (!g.tooltip || !g.tipShown) return;
    TTTOOLINFOW tool{sizeof(tool)};
    tool.hwnd = g.widget;
    tool.uId = reinterpret_cast<UINT_PTR>(g.widget);
    SendMessageW(g.tooltip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&tool));
    g.tipShown = false;
}

// Saves a changed copy of the settings and applies it.
template <typename Change> void ChangeSettings(Change change) {
    Settings next = g.settings;
    change(next);
    SaveSettings(next);
    ApplySettings(next);
}

// Menus read "&" as "underline the next letter"; "&&" shows a real one.
std::wstring MenuLabel(std::wstring text) {
    for (size_t i = text.find(L'&'); i != std::wstring::npos; i = text.find(L'&', i + 2)) text.insert(i, 1, L'&');
    return text;
}

// The right-click menu. Media items first (only what the app supports),
// then which apps to show, then the app's own options.
void ShowMenu() {
    // A copy: the menu runs its own message loop, so g.nowPlaying can change while
    // it's open, and what's chosen must match what was on the menu.
    const MediaInfo m = g.nowPlaying;
    const std::wstring name = m.appName.empty() ? m.appId : m.appName;
    const auto checked = [](bool on) { return MF_STRING | (on ? MF_CHECKED : MF_UNCHECKED); };
    HMENU menu = CreatePopupMenu();
    HMENU switchTo = nullptr, repeat = nullptr, ignored = nullptr;

    if (!g.updateVersion.empty()) {
        AppendMenuW(menu, MF_STRING, kCmdUpdateAvailable, (L"Update available: " + g.updateVersion + L"...").c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    if (!m.appId.empty()) AppendMenuW(menu, MF_STRING, kCmdOpenApp, MenuLabel(L"Open " + name).c_str());
    if (m.sessions.size() > 1) {
        switchTo = CreatePopupMenu();
        for (size_t i = 0; i < m.sessions.size(); ++i) {
            const auto& session = m.sessions[i];
            std::wstring label = session.appName.empty() ? session.appId : session.appName;
            if (!session.title.empty()) label += L" — " + session.title;
            if (session.playing) label += L"  ▶";
            AppendMenuW(switchTo, checked(session.appId == m.appId), kCmdSwitchFirst + i, MenuLabel(label).c_str());
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(switchTo), L"Switch to");
    }
    if (m.canShuffle || m.canRepeat) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (m.canShuffle) AppendMenuW(menu, checked(m.shuffle), kCmdShuffle, L"Shuffle");
    if (m.canRepeat) {
        repeat = CreatePopupMenu();
        AppendMenuW(repeat, checked(m.repeat == RepeatMode::Off), kCmdRepeatOff, L"Off");
        AppendMenuW(repeat, checked(m.repeat == RepeatMode::One), kCmdRepeatOne, L"Repeat this track");
        AppendMenuW(repeat, checked(m.repeat == RepeatMode::All), kCmdRepeatAll, L"Repeat all");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(repeat), L"Repeat");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    const bool shownIsPinned = !g.settings.pinnedApp.empty() &&
                               (_wcsicmp(g.settings.pinnedApp.c_str(), name.c_str()) == 0 ||
                                _wcsicmp(g.settings.pinnedApp.c_str(), m.appId.c_str()) == 0);
    if (!m.appId.empty()) AppendMenuW(menu, checked(shownIsPinned), kCmdPinApp, MenuLabel(L"Pin " + name).c_str());
    if (!g.settings.pinnedApp.empty() && !shownIsPinned) {
        AppendMenuW(menu, MF_STRING, kCmdUnpin, MenuLabel(L"Unpin " + g.settings.pinnedApp).c_str());
    }
    if (!m.appId.empty()) AppendMenuW(menu, MF_STRING, kCmdIgnoreApp, MenuLabel(L"Never show " + name).c_str());
    if (!g.settings.ignoredApps.empty()) {
        ignored = CreatePopupMenu();
        for (size_t i = 0; i < g.settings.ignoredApps.size(); ++i) {
            AppendMenuW(ignored, MF_STRING, kCmdUnignoreFirst + i,
                        MenuLabel(L"Show " + g.settings.ignoredApps[i] + L" again").c_str());
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(ignored), L"Hidden apps");
    }
    AppendMenuW(menu, checked(g.settings.preferMusicApps), kCmdPreferMusic, L"Music apps first");
    AppendMenuW(menu, checked(g.settings.preferNonBrowsers), kCmdPreferNonBrowsers, L"Browsers last");

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, checked(g.settings.stayVisibleWhenPaused), kCmdStayVisible, L"Stay visible when paused");
    AppendMenuW(menu, checked(StartsWithWindows()), kCmdStartWithWindows, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING, kCmdOpenSettings, L"Open settings file");
    AppendMenuW(menu, MF_STRING, kCmdCheckUpdates, L"Check for updates");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"Exit TaskbarMedia");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g.controller); // so the menu closes when clicking elsewhere
    UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, g.controller,
                              nullptr);
    PostMessageW(g.controller, WM_NULL, 0, 0);
    DestroyMenu(menu); // also destroys the submenus attached to it

    if (cmd >= kCmdSwitchFirst && cmd < kCmdSwitchFirst + m.sessions.size()) {
        g.media.ShowSession(m.sessions[cmd - kCmdSwitchFirst].appId);
        return;
    }
    if (cmd >= kCmdUnignoreFirst && cmd < kCmdUnignoreFirst + g.settings.ignoredApps.size()) {
        const size_t index = cmd - kCmdUnignoreFirst;
        ChangeSettings([&](Settings& s) { s.ignoredApps.erase(s.ignoredApps.begin() + index); });
        return;
    }
    switch (cmd) {
    case kCmdOpenApp: ActivateApp(m.appId); break;
    case kCmdShuffle: g.media.Send(m.shuffle ? MediaCommand::ShuffleOff : MediaCommand::ShuffleOn); break;
    case kCmdRepeatOff: g.media.Send(MediaCommand::RepeatOff); break;
    case kCmdRepeatOne: g.media.Send(MediaCommand::RepeatOne); break;
    case kCmdRepeatAll: g.media.Send(MediaCommand::RepeatAll); break;
    case kCmdIgnoreApp: ChangeSettings([&](Settings& s) { s.ignoredApps.push_back(name); }); break;
    case kCmdPinApp: ChangeSettings([&](Settings& s) { s.pinnedApp = shownIsPinned ? L"" : name; }); break;
    case kCmdUnpin: ChangeSettings([](Settings& s) { s.pinnedApp.clear(); }); break;
    case kCmdPreferMusic: ChangeSettings([](Settings& s) { s.preferMusicApps = !s.preferMusicApps; }); break;
    case kCmdPreferNonBrowsers: ChangeSettings([](Settings& s) { s.preferNonBrowsers = !s.preferNonBrowsers; }); break;
    case kCmdStayVisible: ChangeSettings([](Settings& s) { s.stayVisibleWhenPaused = !s.stayVisibleWhenPaused; }); break;
    case kCmdStartWithWindows: SetStartWithWindows(!StartsWithWindows()); break;
    case kCmdSettings: OpenSettings(); break;
    case kCmdOpenSettings: OpenSettingsFile(); break;
    case kCmdUpdateAvailable: OfferUpdate(); break;
    case kCmdCheckUpdates: CheckForUpdates(true); break;
    case kCmdExit: DestroyWindow(g.controller); break;
    }
}

// ---------------------------------------------------------------------------
// Window procedures.

LRESULT CALLBACK WidgetProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE; // never steal focus from the user's app
    case WM_MOUSEMOVE: {
        // Leave tells us to clear the highlight; hover (the mouse resting a
        // moment) shows the tooltip. Re-armed while moving, until it shows.
        if (!g.trackingMouse || !g.tipShown) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | (g.tipShown ? 0u : TME_HOVER), hwnd, HOVER_DEFAULT};
            g.trackingMouse = TrackMouseEvent(&track);
        }
        int hit = HitButton({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
        if (hit != kNoButton) HideTooltip();
        if (hit != g.hovered) {
            g.hovered = hit;
            Render(); // redraw only when the highlighted button changes
        }
        return 0;
    }
    case WM_MOUSEHOVER:
        if (HitButton({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}) == kNoButton) ShowTooltip();
        return 0;
    case WM_MOUSELEAVE:
        g.trackingMouse = false;
        HideTooltip();
        if (g.hovered != kNoButton) {
            g.hovered = kNoButton;
            Render();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        HideTooltip();
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        g.pressed = HitButton(pt);
        if (g.pressed == kNoButton && !g.nowPlaying.appId.empty()) g.pressed = kPressedBody;
        if (g.pressed != kNoButton) {
            SetCapture(hwnd);
            Render();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        int released = HitButton(pt);
        int pressedButton = g.pressed;
        g.pressed = kNoButton;
        if (GetCapture() == hwnd) ReleaseCapture();
        if (pressedButton == kPressedBody && released == kNoButton) {
            TogglePopup(); // anywhere but the buttons
        } else if (pressedButton != kNoButton && released == pressedButton && ButtonEnabled(released)) {
            if (released == kButtonSwitchApp) {
                g.media.SwitchSession(+1);
            } else {
                static constexpr MediaCommand commands[] = {MediaCommand::Previous, MediaCommand::PlayPause,
                                                            MediaCommand::Next};
                g.media.Send(commands[released]);
            }
        }
        Render();
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (g.pressed != kNoButton) {
            g.pressed = kNoButton;
            Render();
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (GET_KEYSTATE_WPARAM(wp) & MK_CONTROL) {
            ChangeVolume(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;
        }
        if (GET_KEYSTATE_WPARAM(wp) & MK_SHIFT) {
            Seek(GET_WHEEL_DELTA_WPARAM(wp)); // up = forward, down = back (like volume: up is more)
            return 0;
        }
        // One scroll gesture = one app, however many notches it has: switch on
        // the first notch, then ignore the wheel until it rests for a moment.
        // Down goes to the next session, up to the previous.
        if (!g.wheelGesture) {
            g.wheelGesture = true;
            g.media.SwitchSession(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1);
        }
        SetTimer(g.controller, kTimerWheelRest, kWheelRestMs, nullptr); // re-armed while scrolling continues
        return 0;
    case WM_RBUTTONUP:
        ShowMenu();
        return 0;
    case WM_DPICHANGED_AFTERPARENT:
        g.dpi = GetDpiForWindow(hwnd);
        ScheduleRelayout();
        return 0;
    case WM_DESTROY:
        if (hwnd == g.widget) {
            // Explorer went away and took our window with it. TaskbarCreated
            // normally brings us back; the retry covers a missed broadcast.
            Log(L"Widget destroyed");
            g.widget = nullptr;
            g.taskbar = nullptr;
            g.placed = {};
            g.fits = false;
            if (g.controller) SetTimer(g.controller, kTimerAttachRetry, kAttachRetryMs, nullptr);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Hidden top-level window. Broadcasts like TaskbarCreated and WM_SETTINGCHANGE
// only reach top-level windows, so the controller outlives the widget.
LRESULT CALLBACK ControllerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g.taskbarCreatedMsg && msg != 0) {
        Log(L"TaskbarCreated: Explorer restarted");
        UnregisterAppBar();
        RegisterAppBar();
        g.fullscreen = false;
        Detach();
        Attach();
        return 0;
    }
    switch (msg) {
    case WM_HOTKEY:
        OnHotkey(static_cast<int>(wp));
        return 0;
    case WM_APP_APPBAR:
        if (wp == ABN_FULLSCREENAPP) {
            g.fullscreen = lp != 0 && ForegroundCoversTaskbar();
            Log(L"Full screen notification: %s (%s)", lp ? L"opened" : L"closed",
                g.fullscreen ? L"confirmed" : L"not covering the taskbar");
            ScheduleProgress();
            ScheduleMarquee();
        }
        return 0;
    case WM_APP_TASKBAR_CHANGED:
        if (++g.layoutEvents % 20 == 1) Log(L"Layout event #%u", g.layoutEvents);
        ScheduleRelayout(); // re-arming the timer debounces bursts
        return 0;
    case WM_APP_GEOMETRY:
        ApplyGeometry();
        return 0;
    case WM_APP_MEDIA:
        if (wp) {
            Log(L"Media error 0x%08lX; the media thread carries on", static_cast<unsigned long>(lp));
            return 0;
        }
        OnMediaChanged();
        return 0;
    case WM_APP_UPDATE:
        OnUpdateResult(std::unique_ptr<UpdateResult>(reinterpret_cast<UpdateResult*>(lp)));
        return 0;
    case WM_TIMER:
        KillTimer(hwnd, wp);
        if (wp == kTimerRelayout && g.taskbar) {
            g.watcher.Refresh(g.taskbar);
        } else if (wp == kTimerAttachRetry) {
            Attach();
        } else if (wp == kTimerProgress) {
            Render(Redraw::Seekbar);
            ScheduleProgress();
        } else if (wp == kTimerIdleHide) {
            g.idleHidden = true;
            UpdateVisibility();
        } else if (wp == kTimerWheelRest) {
            g.wheelGesture = false;
        } else if (wp == kTimerMarquee) {
            OnMarqueeTick();
        } else if (wp == kTimerFade) {
            SetTimer(hwnd, kTimerFade, kFadeFrameMs, nullptr); // FadeTick stops it when done
            FadeTick();
        } else if (wp == kTimerNoMedia) {
            g.noMediaPending = false;
            ApplyLatestMedia();
        } else if (wp == kTimerFlash) {
            g.flashText.clear();
            Render();
        } else if (wp == kTimerUpdateCheck) {
            CheckForUpdates(false);
            ScheduleUpdateCheck(kUpdateCheckIntervalMs);
        } else if (wp == kTimerSettingsReload) {
            if (Settings next = LoadSettings(); !(next == g.settings)) {
                Log(L"Settings file changed; applying");
                ApplySettings(next);
            }
        }
        return 0;
    case WM_SETTINGCHANGE:
        if (lp && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) {
            bool light = ReadLightTheme();
            if (light != g.lightTheme) {
                g.lightTheme = light;
                Log(L"Theme changed: %s", light ? L"light" : L"dark");
                ClosePopup(); // its backdrop and colors were set for the old theme
                SettingsWindowRefresh();
                Render();
            }
        }
        ScheduleRelayout(); // taskbar alignment or Widgets may have changed
        return 0;
    case WM_DISPLAYCHANGE:
        ScheduleRelayout();
        return 0;
    case WM_DESTROY:
        Log(L"Exiting (%u layout events, %u media evaluations, %u of them timeline-only)", g.layoutEvents,
            g.media.Evaluations(), g.media.TimelineOnlyEvaluations());
        if (const unsigned total = g.renders + g.seekbarRenders + g.marqueeRenders) {
            LARGE_INTEGER freq;
            QueryPerformanceFrequency(&freq);
            const double ms = 1000.0 / freq.QuadPart;
            auto average = [&](int64_t ticks, unsigned count) { return count ? ms * ticks / count : 0.0; };
            Log(L"Renders: %u full at %.2f ms, %u seekbar at %.2f ms, %u marquee at %.3f ms; presenting %.2f ms",
                g.renders, average(g.drawTicks, g.renders), g.seekbarRenders,
                average(g.seekbarTicks, g.seekbarRenders), g.marqueeRenders,
                average(g.marqueeTicks, g.marqueeRenders), average(g.presentTicks, total));
        }
        for (UINT_PTR timer : {kTimerRelayout, kTimerAttachRetry, kTimerProgress, kTimerIdleHide, kTimerWheelRest,
                               kTimerMarquee, kTimerSettingsReload, kTimerFlash, kTimerFade, kTimerNoMedia,
                               kTimerUpdateCheck}) {
            KillTimer(hwnd, timer);
        }
        ClosePopup();
        CloseSettingsWindow();
        UnregisterAppBar();
        for (int id : {kHotkeyPlayPause, kHotkeyNext, kHotkeyPrevious, kHotkeySwitchApp}) UnregisterHotKey(hwnd, id);
        g.controller = nullptr;
        Detach();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    HANDLE singleInstance = CreateMutexW(nullptr, TRUE, L"TaskbarMedia.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    // The UI thread uses the shell (app windows, launching) and Core Audio (volume).
    const HRESULT comInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    OpenLog();
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES}; // tooltips
    InitCommonControlsEx(&controls);
    g.instance = instance;
    g.settings = LoadSettings();
    g.lightTheme = ReadLightTheme();
    g.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = ControllerProc;
    wc.lpszClassName = kControllerClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = WidgetProc;
    wc.lpszClassName = kWidgetClass;
    RegisterClassExW(&wc);

    // Top-level but never shown: receives broadcasts, owns the menu.
    g.controller = CreateWindowExW(WS_EX_TOOLWINDOW, kControllerClass, L"TaskbarMedia", WS_POPUP, 0, 0, 0, 0,
                                   nullptr, nullptr, instance, nullptr);
    // --no-media: diagnostic switch to measure the cost of media sessions alone.
    const bool mediaEnabled = !wcsstr(GetCommandLineW(), L"--no-media");
    g.media.SetFilter(FilterFrom(g.settings)); // before Start, so ignored apps never flash up
    if (!g.controller || !g.watcher.Start(g.controller, WM_APP_GEOMETRY, WM_APP_TASKBAR_CHANGED) ||
        (mediaEnabled && !g.media.Start(g.controller, WM_APP_MEDIA))) {
        return 1;
    }
    Log(L"Started (theme %s; threads: ui %lu, taskbar %lu, media %lu)", g.lightTheme ? L"light" : L"dark",
        GetCurrentThreadId(), g.watcher.ThreadId(), g.media.ThreadId());
    RegisterAppBar();
    RegisterHotkeys();
    Attach();
    ScheduleUpdateCheck(kFirstUpdateCheckMs);

    // Windows signals this handle when the settings folder changes, so hand
    // edits apply on save without polling the file. The folder also holds the
    // log, so only a new write time on settings.ini itself leads to a reload.
    const std::wstring settingsPath = SettingsPath();
    HANDLE settingsChanged = FindFirstChangeNotificationW(
        settingsPath.substr(0, settingsPath.find_last_of(L'\\')).c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE);
    if (settingsChanged == INVALID_HANDLE_VALUE) settingsChanged = nullptr;
    auto settingsWriteTime = [&] {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        GetFileAttributesExW(settingsPath.c_str(), GetFileExInfoStandard, &data);
        return (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    };
    uint64_t settingsWritten = settingsWriteTime();

    MSG msg;
    for (bool running = true; running;) {
        const DWORD woke = MsgWaitForMultipleObjectsEx(settingsChanged ? 1 : 0, &settingsChanged, INFINITE,
                                                       QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (settingsChanged && woke == WAIT_OBJECT_0) {
            FindNextChangeNotification(settingsChanged);
            if (const uint64_t written = settingsWriteTime(); written != settingsWritten) {
                settingsWritten = written;
                SetTimer(g.controller, kTimerSettingsReload, kSettingsSettleMs, nullptr);
            }
            continue;
        }
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (settingsChanged) FindCloseChangeNotification(settingsChanged);

    g.media.Stop();
    g.watcher.Stop();
    g.titleFormat.Reset();
    g.artistFormat.Reset();
    g.iconFormat.Reset();
    g.smallIconFormat.Reset();
    g.target.Reset();
    g.dwrite.Reset();
    g.d2d.Reset();
    FreeBitmap();
    if (g.log) fclose(g.log);
    if (singleInstance) CloseHandle(singleInstance);
    if (SUCCEEDED(comInit)) CoUninitialize();
    return 0;
}
