#include "LangBarButton.h"

#include <oleauto.h>
#include <olectl.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "TextService.h"
#include "resource.h"

namespace nova {

namespace {

constexpr DWORD kSinkCookie = 0x4E434A31;  // Only one sink is supported.
constexpr wchar_t kMenuOwnerClass[] = L"NovaChangJieMenuOwner";
constexpr wchar_t kButtonProp[] = L"NovaChangJieButton";
constexpr UINT_PTR kMenuTimer = 1;

enum MenuId : UINT {
    kCmdChinese = 1,
    kCmdFullShape,
    kCmdPunct,
    kCmdSimplified,
    kCmdInputPad,
    kCmdUserPhrases,
    kCmdSettings,
};

bool TaskbarIsLight() {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value != 0;
    }
    return false;
}

// Coverage (0..1) of a moon badge at pixel (x, y), 4x4 supersampled. A full
// moon is a disc; a half moon is its left half.
float MoonCoverage(int x, int y, float cx, float cy, float r, bool full) {
    int hits = 0;
    for (int sy = 0; sy < 4; ++sy) {
        for (int sx = 0; sx < 4; ++sx) {
            float px = x + (sx + 0.5f) / 4.0f, py = y + (sy + 0.5f) / 4.0f;
            float dx = px - cx, dy = py - cy;
            const bool in = dx * dx + dy * dy <= r * r && (full || dx <= 0);
            hits += in ? 1 : 0;
        }
    }
    return hits / 16.0f;
}

// Coverage (0..1) of a tick filling a size x size box at pixel (x, y), 4x4
// supersampled: the points near either of its two strokes.
float TickCoverage(int x, int y, int size) {
    constexpr float kPoints[3][2] = {{0.16f, 0.52f}, {0.40f, 0.76f}, {0.86f, 0.28f}};
    const float half = std::max(0.75f, size * 0.055f);  // Half the line width.
    int hits = 0;
    for (int s = 0; s < 16; ++s) {
        const float px = x + (s % 4 + 0.5f) / 4.0f, py = y + (s / 4 + 0.5f) / 4.0f;
        for (int i = 0; i < 2; ++i) {
            const float ax = kPoints[i][0] * size, ay = kPoints[i][1] * size;
            const float bx = kPoints[i + 1][0] * size - ax, by = kPoints[i + 1][1] * size - ay;
            const float t = std::clamp(((px - ax) * bx + (py - ay) * by) / (bx * bx + by * by), 0.0f, 1.0f);
            const float dx = px - ax - t * bx, dy = py - ay - t * by;
            if (dx * dx + dy * dy <= half * half) {
                ++hits;
                break;
            }
        }
    }
    return hits / 16.0f;
}

// Fills a size x size top-down 32-bit buffer with an icon from this DLL. Only
// the alpha channel is meant to be used; the caller picks the colour.
bool LoadIconPixels(UINT id, int size, void* bits) {
    HICON icon = static_cast<HICON>(
        LoadImageW(g_hInstance, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR));
    if (!icon) {
        return false;
    }
    ICONINFO ii = {};
    bool ok = false;
    if (GetIconInfo(icon, &ii)) {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = size;
        bi.bmiHeader.biHeight = -size;  // Top-down.
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC screen = GetDC(nullptr);
        ok = ii.hbmColor && GetDIBits(screen, ii.hbmColor, 0, size, bits, &bi, DIB_RGB_COLORS) == size;
        ReleaseDC(nullptr, screen);
        if (ii.hbmColor) {
            DeleteObject(ii.hbmColor);
        }
        if (ii.hbmMask) {
            DeleteObject(ii.hbmMask);
        }
    }
    DestroyIcon(icon);
    return ok;
}

// Renders the mode glyph (中 / 简 / 英) with a moon badge in the top-right
// corner: a half moon (lit on the left) for 半形, a full moon for 全形.
HICON CreateModeIcon(UINT glyphId, bool fullMoon, COLORREF color) {
    UINT dpi = GetDpiForSystem();
    int size = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    if (size <= 0) {
        size = 16;
    }
    std::vector<BYTE> glyph(static_cast<size_t>(size) * size * 4);
    if (!LoadIconPixels(glyphId, size, glyph.data())) {
        return nullptr;
    }

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;  // Top-down.
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC screen = GetDC(nullptr);
    HBITMAP color32 = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screen);
    if (!color32 || !bits) {
        return nullptr;
    }

    // The glyph is centred with this margin: move it into the lower-left corner,
    // leaving the top-right one for the moon.
    const int margin = (size + 8) / 16;
    const float r = size * 0.19f;
    const float cx = size - r - 0.25f, cy = r + 0.25f;
    const float gap = r + std::max(1.0f, size / 16.0f);  // Clear space around the moon.
    auto* px = static_cast<BYTE*>(bits);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x, px += 4) {
            const int gx = x + margin, gy = y - margin;
            float glyphA = gx < size && gy >= 0 ? glyph[(static_cast<size_t>(gy) * size + gx) * 4 + 3] / 255.0f : 0.0f;
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            if (dx * dx + dy * dy < gap * gap) {
                glyphA = 0;
            }
            float a = std::max(glyphA, MoonCoverage(x, y, cx, cy, r, fullMoon));
            BYTE alpha = static_cast<BYTE>(a * 255.0f + 0.5f);
            // Premultiplied colour, as icons expect.
            px[0] = static_cast<BYTE>(GetBValue(color) * alpha / 255);
            px[1] = static_cast<BYTE>(GetGValue(color) * alpha / 255);
            px[2] = static_cast<BYTE>(GetRValue(color) * alpha / 255);
            px[3] = alpha;
        }
    }
    std::vector<BYTE> maskBits(static_cast<size_t>((size + 15) / 16 * 2) * size, 0);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, maskBits.data());
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmColor = color32;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color32);
    return icon;
}

// What a menu icon shows: an icon from this DLL, a symbol from the Windows icon
// font, the full moon that the taskbar icon uses for 全形, or a tick.
enum class MenuIconKind {
    Resource,
    Symbol,
    Moon,
    Tick
};

// The Windows 11 icon font, or its Windows 10 predecessor. The symbols used
// here have the same code points in both.
const wchar_t* SymbolFontName(HDC dc) {
    static constexpr wchar_t kFluent[] = L"Segoe Fluent Icons";
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(lf.lfFaceName, kFluent);
    bool found = false;
    EnumFontFamiliesExW(
        dc, &lf,
        [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM param) -> int {
            *reinterpret_cast<bool*>(param) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&found), 0);
    return found ? kFluent : L"Segoe MDL2 Assets";
}

// A premultiplied 32-bit bitmap, which the caller deletes. `value` is the
// resource ID or the symbol's code point. Null on failure.
HBITMAP CreateMenuBitmap(MenuIconKind kind, UINT value, int size, COLORREF color) {
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;  // Top-down.
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) {
        return nullptr;
    }
    std::memset(bits, 0, static_cast<size_t>(size) * size * 4);

    if (kind == MenuIconKind::Resource && !LoadIconPixels(value, size, bits)) {
        DeleteObject(bitmap);
        return nullptr;
    }
    if (kind == MenuIconKind::Symbol) {
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ oldBmp = SelectObject(dc, bitmap);
        const wchar_t glyph = static_cast<wchar_t>(value);
        HFONT font = CreateFontW(-size, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                 DEFAULT_PITCH, SymbolFontName(dc));
        HGDIOBJ oldFont = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        // Centred by hand: DT_CENTER does not centre text wider than the box.
        SIZE extent = {};
        GetTextExtentPoint32W(dc, &glyph, 1, &extent);
        TextOutW(dc, (size - extent.cx) / 2, (size - extent.cy) / 2, &glyph, 1);
        GdiFlush();
        SelectObject(dc, oldFont);
        SelectObject(dc, oldBmp);
        DeleteObject(font);
        DeleteDC(dc);
    }

    auto* px = static_cast<BYTE*>(bits);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x, px += 4) {
            int alpha = px[2];  // White-on-black coverage of the symbol.
            if (kind == MenuIconKind::Moon) {
                alpha = static_cast<int>(
                    MoonCoverage(x, y, size / 2.0f, size / 2.0f, size * 0.38f, true) * 255.0f + 0.5f);
            } else if (kind == MenuIconKind::Tick) {
                alpha = static_cast<int>(TickCoverage(x, y, size) * 255.0f + 0.5f);
            } else if (kind == MenuIconKind::Resource) {
                alpha = px[3];
            }
            px[0] = static_cast<BYTE>(GetBValue(color) * alpha / 255);
            px[1] = static_cast<BYTE>(GetGValue(color) * alpha / 255);
            px[2] = static_cast<BYTE>(GetRValue(color) * alpha / 255);
            px[3] = static_cast<BYTE>(alpha);
        }
    }
    return bitmap;
}

// The image of a menu item, for MENUITEMINFO::hbmpItem: a column that holds a
// tick when `checked`, then the icon. Windows does not draw its own tick beside
// an image (it only shades the image, which is invisible in the Windows 11
// theme). Tools that restyle menus (StartAllBack) start the text right at the
// end of the image, so that has a margin. The caller deletes it after the menu is
// destroyed.
HBITMAP CreateMenuImage(MenuIconKind kind, UINT value, bool checked, int size, COLORREF color) {
    const int left = size + size / 4, width = left + size + size * 3 / 8;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -size;  // Top-down.
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP image = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!image || !bits) {
        return nullptr;
    }
    std::memset(bits, 0, static_cast<size_t>(width) * size * 4);
    auto put = [&](HBITMAP part, int x) {
        DIBSECTION ds = {};
        if (part && GetObjectW(part, sizeof(ds), &ds) && ds.dsBm.bmBits) {
            for (int y = 0; y < size; ++y) {
                std::memcpy(static_cast<BYTE*>(bits) + (static_cast<size_t>(y) * width + x) * 4,
                            static_cast<const BYTE*>(ds.dsBm.bmBits) + static_cast<size_t>(y) * size * 4,
                            static_cast<size_t>(size) * 4);
            }
        }
        if (part) {
            DeleteObject(part);
        }
    };
    if (checked) {
        put(CreateMenuBitmap(MenuIconKind::Tick, 0, size, color), 0);
    }
    put(CreateMenuBitmap(kind, value, size, color), left);
    return image;
}

// Gives an image from CreateMenuImage another colour.
void RecolorMenuImage(HBITMAP image, COLORREF color) {
    DIBSECTION ds = {};
    if (!GetObjectW(image, sizeof(ds), &ds) || !ds.dsBm.bmBits) {
        return;
    }
    GdiFlush();
    auto* px = static_cast<BYTE*>(ds.dsBm.bmBits);
    for (LONG i = 0; i < ds.dsBm.bmWidth * ds.dsBm.bmHeight; ++i, px += 4) {
        px[0] = static_cast<BYTE>(GetBValue(color) * px[3] / 255);
        px[1] = static_cast<BYTE>(GetGValue(color) * px[3] / 255);
        px[2] = static_cast<BYTE>(GetRValue(color) * px[3] / 255);
    }
}

// The menu that is open, as the menu owner's GWLP_USERDATA.
struct OpenMenu {
    HMENU menu = nullptr;
    std::vector<HBITMAP> images;   // The menu does not own them.
    std::vector<HBITMAP> enabled;  // Those of items that are not greyed.
    bool colored = false;
};

// The images are black, like the text of a light menu. The menu belongs to the
// application's process, which may draw it dark instead, and Windows does not
// tell: look at the menu once it is open. It paints itself into a bitmap for
// that, as the pixels of its window cannot be read. (Drawing the images on
// demand, HBMMENU_CALLBACK, would lose the theme of the whole menu.)
// What counts is the text, not the background: a translucent menu, as
// StartAllBack makes them, paints a black background even when it looks light.
void MatchMenuText(OpenMenu& open, HWND menuWindow) {
    HIGHCONTRASTW hc = {sizeof(hc)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON)) {
        return;
    }
    RECT rc = {}, item = {};
    GetClientRect(menuWindow, &rc);
    if (!GetMenuItemRect(nullptr, open.menu, 0, &item)) {
        return;  // Never greyed.
    }
    MapWindowPoints(nullptr, menuWindow, reinterpret_cast<POINT*>(&item), 2);
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, std::max(1L, rc.right), std::max(1L, rc.bottom));
    ReleaseDC(nullptr, screen);
    HGDIOBJ old = SelectObject(dc, bitmap);
    PatBlt(dc, 0, 0, rc.right, rc.bottom, WHITENESS);  // Taken as light if nothing is painted.
    SendMessageW(menuWindow, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND);
    auto brightness = [&](int x, int y) {
        const COLORREF c = GetPixel(dc, x, y);
        return c == CLR_INVALID ? 255 : (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
    };
    const int back = brightness(2, rc.bottom / 2);  // Left of the images.
    int light = 0;  // Pixels of the item that are clearly lighter: light text.
    for (int y = item.top + 2; y < item.bottom - 2; ++y) {
        for (int x = item.left + 4; x < item.right - 4; ++x) {
            light += brightness(x, y) > back + 80;
        }
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    // Such tools also draw their own tick, over the images: keep only ours.
    const bool restyled = back == 0;  // The dark menus of Windows are grey.
    if (restyled) {
        for (int i = GetMenuItemCount(open.menu); i-- > 0;) {
            CheckMenuItem(open.menu, i, MF_BYPOSITION | MF_UNCHECKED);
        }
    }
    if (light >= 20) {
        for (HBITMAP image : open.enabled) {
            RecolorMenuImage(image, RGB(255, 255, 255));
        }
    } else if (!restyled) {
        return;
    }
    RedrawWindow(menuWindow, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

// Makes `hwnd` the foreground window. Windows refuses that to a process that did
// not get the last input, as when the classic taskbar of StartAllBack got the
// click. A mouse input that does nothing makes this process the last one.
void TakeForeground(HWND hwnd) {
    SetForegroundWindow(hwnd);
    if (GetForegroundWindow() == hwnd) {
        return;
    }
    INPUT nothing = {};
    nothing.type = INPUT_MOUSE;
    SendInput(1, &nothing, sizeof(nothing));
    SetForegroundWindow(hwnd);
}

LRESULT CALLBACK MenuOwnerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_ENTERIDLE && wParam == MSGF_MENU) {  // The menu is shown and waits for input.
        auto* open = reinterpret_cast<OpenMenu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (open && !open->colored) {
            open->colored = true;
            MatchMenuText(*open, reinterpret_cast<HWND>(lParam));
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace

LangBarButton::LangBarButton(TextService* owner) : owner_(owner) { DllAddRef(); }

LangBarButton::~LangBarButton() {
    if (menuOwner_) {
        DestroyWindow(menuOwner_);
    }
    DllRelease();
}

void LangBarButton::Detach() {
    owner_ = nullptr;
    sink_.Reset();
    if (menuOwner_) {
        DestroyWindow(menuOwner_);
        menuOwner_ = nullptr;
    }
}

void LangBarButton::Update() {
    if (sink_) {
        sink_->OnUpdate(TF_LBI_ICON | TF_LBI_TEXT | TF_LBI_TOOLTIP);
    }
}

STDMETHODIMP LangBarButton::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) {
        return E_INVALIDARG;
    }
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_ITfLangBarItem || riid == IID_ITfLangBarItemButton) {
        *ppv = static_cast<ITfLangBarItemButton*>(this);
    } else if (riid == IID_ITfSource) {
        *ppv = static_cast<ITfSource*>(this);
    }
    if (!*ppv) {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) LangBarButton::AddRef() { return ++refs_; }

STDMETHODIMP_(ULONG) LangBarButton::Release() {
    ULONG r = --refs_;
    if (r == 0) {
        delete this;
    }
    return r;
}

// 中 (or 简 for simplified output) in Chinese mode, 英 in English mode.
const wchar_t* LangBarButton::ModeGlyph() const {
    if (!owner_) {
        return L"中";
    }
    const Engine& e = owner_->GetEngine();
    if (!e.Chinese()) {
        return L"英";
    }
    return e.GetOptions().outputSimplified ? L"简" : L"中";
}

// 全形 shows a full moon, 半形 a half moon, in Chinese and English mode alike.
bool LangBarButton::FullMoon() const { return owner_ && owner_->GetEngine().FullShape(); }

STDMETHODIMP LangBarButton::GetInfo(TF_LANGBARITEMINFO* pInfo) {
    if (!pInfo) {
        return E_INVALIDARG;
    }
    pInfo->clsidService = CLSID_NovaTextService;
    pInfo->guidItem = GUID_LBI_INPUTMODE;
    pInfo->dwStyle = TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_SHOWNINTRAY;
    pInfo->ulSort = 0;
    wcscpy_s(pInfo->szDescription, L"Nova 新倉頡 輸入模式");
    return S_OK;
}

STDMETHODIMP LangBarButton::GetStatus(DWORD* pdwStatus) {
    if (!pdwStatus) {
        return E_INVALIDARG;
    }
    *pdwStatus = 0;
    return S_OK;
}

STDMETHODIMP LangBarButton::Show(BOOL) { return E_NOTIMPL; }

STDMETHODIMP LangBarButton::GetTooltipString(BSTR* pbstrToolTip) {
    if (!pbstrToolTip) {
        return E_INVALIDARG;
    }
    std::wstring tip = owner_ && owner_->IsQuick() ? std::wstring(kQuickServiceName) + L" - " : std::wstring(kServiceName) + L" - ";
    if (owner_) {
        const Engine& e = owner_->GetEngine();
        tip += !e.Chinese() ? L"英文" : e.GetOptions().outputSimplified ? L"簡體中文"
                                                                        : L"正體中文";
        tip += FullMoon() ? L" / 全形" : L" / 半形";
        tip += e.ChinesePunct() ? L" / 中文標點" : L" / 英文標點";
    }
    *pbstrToolTip = SysAllocString(tip.c_str());
    return *pbstrToolTip ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP LangBarButton::OnClick(TfLBIClick click, POINT pt, const RECT*) {
    if (!owner_) {
        return S_OK;
    }
    ComPtr<LangBarButton> keep(this);
    if (click == TF_LBI_CLK_LEFT) {
        owner_->ToggleChinese();
    } else if (click == TF_LBI_CLK_RIGHT) {
        OpenMenuAt(pt);
    }
    return S_OK;
}

STDMETHODIMP LangBarButton::InitMenu(ITfMenu*) { return S_OK; }
STDMETHODIMP LangBarButton::OnMenuSelect(UINT wID) {
    RunCommand(wID);
    return S_OK;
}

STDMETHODIMP LangBarButton::GetIcon(HICON* phIcon) {
    if (!phIcon) {
        return E_INVALIDARG;
    }
    COLORREF color = TaskbarIsLight() ? RGB(0, 0, 0) : RGB(255, 255, 255);
    const wchar_t* glyph = ModeGlyph();
    *phIcon = CreateModeIcon(glyph[0] == L'英' ? IDI_MODE_ENGLISH : glyph[0] == L'简' ? IDI_MODE_SIMPLIFIED
                                                                                      : IDI_MODE_CHINESE,
                             FullMoon(), color);  // Caller destroys it.
    return *phIcon ? S_OK : E_FAIL;
}

STDMETHODIMP LangBarButton::GetText(BSTR* pbstrText) {
    if (!pbstrText) {
        return E_INVALIDARG;
    }
    *pbstrText = SysAllocString(ModeGlyph());
    return *pbstrText ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP LangBarButton::AdviseSink(REFIID riid, IUnknown* punk, DWORD* pdwCookie) {
    if (!punk || !pdwCookie) {
        return E_INVALIDARG;
    }
    if (riid != IID_ITfLangBarItemSink) {
        return CONNECT_E_CANNOTCONNECT;
    }
    if (sink_) {
        return CONNECT_E_ADVISELIMIT;
    }
    if (FAILED(punk->QueryInterface(IID_PPV_ARGS(&sink_)))) {
        sink_.Reset();
        return E_NOINTERFACE;
    }
    *pdwCookie = kSinkCookie;
    return S_OK;
}

STDMETHODIMP LangBarButton::UnadviseSink(DWORD dwCookie) {
    if (dwCookie != kSinkCookie || !sink_) {
        return CONNECT_E_NOCONNECTION;
    }
    sink_.Reset();
    return S_OK;
}

void LangBarButton::OpenMenuAt(POINT pt) {
    if (!EnsureMenuOwner()) {
        return;
    }
    // An IMM32 application gets the finished sentence through messages, which
    // go to the window with the focus: let them arrive before the menu takes
    // it. A timer fires only when no other message is waiting. Wait even when
    // nothing is being composed: if the click took the focus from the text
    // field, the sentence was finished just now.
    if (owner_->GetEngine().IsComposing()) {
        owner_->FinishComposition();
    }
    menuPoint_ = pt;
    SetPropW(menuOwner_, kButtonProp, this);
    if (!SetTimer(menuOwner_, kMenuTimer, USER_TIMER_MINIMUM, OnMenuTimer)) {
        ShowMenu(pt);
    }
}

void CALLBACK LangBarButton::OnMenuTimer(HWND hwnd, UINT, UINT_PTR id, DWORD) {
    KillTimer(hwnd, id);
    // The button destroys the window when it goes away.
    ComPtr<LangBarButton> button(static_cast<LangBarButton*>(RemovePropW(hwnd, kButtonProp)));
    if (button) {
        button->ShowMenu(button->menuPoint_);
    }
}

bool LangBarButton::EnsureMenuOwner() {
    if (!owner_) {
        return false;
    }
    if (!menuOwner_) {
        WNDCLASSEXW wc = {sizeof(wc)};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = g_hInstance;
        wc.lpszClassName = kMenuOwnerClass;
        RegisterClassExW(&wc);  // Fails harmlessly if already registered.
        menuOwner_ = CreateWindowExW(WS_EX_TOOLWINDOW, kMenuOwnerClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                     g_hInstance, nullptr);
        if (!menuOwner_) {
            return false;
        }
        // Not in the class, which outlives this DLL in the process.
        SetWindowLongPtrW(menuOwner_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(MenuOwnerProc));
    }
    return true;
}

void LangBarButton::ShowMenu(POINT pt) {
    if (!EnsureMenuOwner()) {
        return;
    }
    const Engine& e = owner_->GetEngine();
    const bool secure = owner_->IsSecureMode();
    HMENU menu = CreatePopupMenu();
    const int iconSize = std::max(16, GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForWindow(menuOwner_)));
    OpenMenu open;
    open.menu = menu;
    auto add = [&](UINT id, const wchar_t* text, MenuIconKind kind, UINT icon, bool checked,
                   bool enabled = true) {
        AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0) | (enabled ? 0 : MF_GRAYED), id, text);
        MENUITEMINFOW mii = {sizeof(mii)};
        mii.fMask = MIIM_BITMAP;
        mii.hbmpItem = CreateMenuImage(kind, icon, checked, iconSize,
                                       GetSysColor(enabled ? COLOR_MENUTEXT : COLOR_GRAYTEXT));
        if (!mii.hbmpItem) {
            return;
        }
        open.images.push_back(mii.hbmpItem);
        if (enabled) {
            open.enabled.push_back(mii.hbmpItem);
        }
        SetMenuItemInfoW(menu, id, FALSE, &mii);
    };
    // Name only the Shift keys that switch Chinese/English.
    const bool leftShift = e.GetOptions().leftShift == ShiftAction::ToggleChinese;
    const bool rightShift = e.GetOptions().rightShift == ShiftAction::ToggleChinese;
    const wchar_t* chinese = leftShift && rightShift ? L"中文輸入\tShift"
                             : leftShift             ? L"中文輸入\t左 Shift"
                             : rightShift            ? L"中文輸入\t右 Shift"
                                                     : L"中文輸入";
    add(kCmdChinese, chinese, MenuIconKind::Resource, IDI_MODE_CHINESE, e.Chinese());
    add(kCmdFullShape, L"全形\tShift+空白鍵", MenuIconKind::Moon, 0, e.FullShape());
    add(kCmdPunct, L"中文標點", MenuIconKind::Resource, IDI_MENU_PUNCT, e.ChinesePunct());
    add(kCmdSimplified, L"輸出簡體中文", MenuIconKind::Resource, IDI_MODE_SIMPLIFIED, e.GetOptions().outputSimplified);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(kCmdInputPad, L"輸入法整合器…", MenuIconKind::Resource, IDI_INPUT_PAD, false, !secure);
    add(kCmdUserPhrases, L"使用者造詞…", MenuIconKind::Symbol, 0xE82D, false, !secure);
    add(kCmdSettings, L"設定…", MenuIconKind::Symbol, 0xE713, false, !secure);
    const HWND app = owner_->DocumentWindow();  // Before the menu takes the focus.
    SetWindowLongPtrW(menuOwner_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&open));
    const HWND before = GetForegroundWindow();  // The application or the taskbar.
    TakeForeground(menuOwner_);
    // For MatchMenuText: no TPM_NONOTIFY, which could hold back
    // WM_ENTERIDLE, and no fading in, which would paint over the new colour.
    UINT cmd = static_cast<UINT>(TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_NOANIMATION,
                                                  pt.x, pt.y, menuOwner_, nullptr));
    DestroyMenu(menu);
    for (HBITMAP image : open.images) {
        DeleteObject(image);
    }
    if (!menuOwner_) {
        return;  // Detached while the menu was open.
    }
    SetWindowLongPtrW(menuOwner_, GWLP_USERDATA, 0);
    PostMessageW(menuOwner_, WM_NULL, 0, 0);
    // Give the focus back to the application, or what is typed next goes to the
    // hidden menu owner or the taskbar. Not if the user has clicked another
    // window meanwhile.
    const HWND front = GetForegroundWindow();
    if (app && front != app && (front == menuOwner_ || front == before)) {
        TakeForeground(app);
    }
    RunCommand(cmd);
}

void LangBarButton::RunCommand(UINT id) {
    if (!owner_) {
        return;
    }
    switch (id) {
    case kCmdChinese:
        owner_->ToggleChinese();
        break;
    case kCmdFullShape:
        owner_->ToggleFullShape();
        break;
    case kCmdPunct:
        owner_->ToggleChinesePunct();
        break;
    case kCmdSimplified:
        owner_->ToggleSimplified();
        break;
    case kCmdInputPad:
        owner_->OpenInputPad();
        break;
    case kCmdUserPhrases:
        owner_->OpenUserPhrases();
        break;
    case kCmdSettings:
        owner_->OpenSettings();
        break;
    default:
        break;
    }
}

}  // namespace nova
