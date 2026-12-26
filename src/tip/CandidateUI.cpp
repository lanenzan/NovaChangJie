#include "CandidateUI.h"

#include <dwmapi.h>
#include <oleauto.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "TextService.h"

namespace nova {

namespace {

constexpr wchar_t kWindowClass[] = L"NovaChangJieCandidateWindow";
constexpr wchar_t kReadingClass[] = L"NovaChangJieReadingWindow";
constexpr wchar_t kBalloonClass[] = L"NovaChangJieBalloonWindow";
constexpr wchar_t kBalloonTitle[] = L"提示：多功能前導字元鍵";
constexpr wchar_t kBalloonButton[] = L"不再顯示此提示";
constexpr wchar_t kClassicTitle[] = L"候選字";
constexpr float kPadding = 5.0f;

const wchar_t* BalloonIntro(PrefixKey key) {
    return key == PrefixKey::Apostrophe ? L"剛才按了 ' 鍵。接著按下列的鍵，可以："
                                        : L"剛才按了 ` 鍵。接著按下列的鍵，可以：";
}

constexpr float kGap = 8.0f;
constexpr float kArrowWidth = 22.0f;
// Posted on WM_DPICHANGED: measure and place the popup again for the new
// DPI, outside the SetWindowPos call that moved it.
constexpr UINT kRelayoutMessage = WM_APP + 1;
std::atomic<bool> g_classRegistered{false};
std::atomic<bool> g_readingClassRegistered{false};
std::atomic<bool> g_balloonClassRegistered{false};

D2D1_COLOR_F Rgb(UINT32 rgb, float alpha = 1.0f) {
    return D2D1::ColorF(rgb, alpha);
}

D2D1_COLOR_F FromColorRef(COLORREF c, float alpha = 1.0f) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, alpha);
}

DWORD ReadUserDword(const wchar_t* key, const wchar_t* name, DWORD fallback) {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS) {
        return value;
    }
    return fallback;
}

bool AppsUseDarkTheme() {
    return ReadUserDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                         L"AppsUseLightTheme", 1) == 0;
}

bool HighContrast() {
    HIGHCONTRASTW hc = {sizeof(hc)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
}

D2D1_COLOR_F AccentColor(bool dark) {
    // DWM stores the accent as 0xAABBGGRR.
    DWORD abgr = ReadUserDword(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0xFFC06700);
    float r = (abgr & 0xFF) / 255.0f, g = ((abgr >> 8) & 0xFF) / 255.0f, b = ((abgr >> 16) & 0xFF) / 255.0f;
    if (dark) {  // Lighten for contrast on a dark surface.
        r = r + (1 - r) * 0.45f;
        g = g + (1 - g) * 0.45f;
        b = b + (1 - b) * 0.45f;
    }
    return D2D1::ColorF(r, g, b, 1.0f);
}

float MeasureWidth(IDWriteFactory* factory, IDWriteTextFormat* format, const std::wstring& s) {
    if (s.empty()) {
        return 0;
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), format, 4096.0f, 4096.0f,
                                         &layout))) {
        return 0;
    }
    DWRITE_TEXT_METRICS m = {};
    layout->GetMetrics(&m);
    return std::ceil(m.widthIncludingTrailingWhitespace);
}

// Where a popup of w x h pixels goes: below the anchor (the caret), or above
// it when there is no room, kept on the monitor's work area.
POINT PopupPosition(bool haveAnchor, const RECT& anchor, int w, int h) {
    POINT pt;
    LONG anchorTop;
    if (haveAnchor) {
        pt = {anchor.left, anchor.bottom + 2};
        anchorTop = anchor.top;
    } else {
        GUITHREADINFO gti = {sizeof(gti)};
        if (GetGUIThreadInfo(GetCurrentThreadId(), &gti) && gti.hwndCaret) {
            POINT tl = {gti.rcCaret.left, gti.rcCaret.top}, br = {gti.rcCaret.left, gti.rcCaret.bottom};
            ClientToScreen(gti.hwndCaret, &tl);
            ClientToScreen(gti.hwndCaret, &br);
            pt = {br.x, br.y + 2};
            anchorTop = tl.y;
        } else {
            GetCursorPos(&pt);
            pt.y += 20;
            anchorTop = pt.y - 20;
        }
    }
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& work = mi.rcWork;
    if (pt.y + h > work.bottom) {
        pt.y = anchorTop - h - 2;  // Flip above the text.
    }
    pt.x = std::max(work.left, std::min(pt.x, work.right - w));
    pt.y = std::max(work.top, std::min(pt.y, work.bottom - h));
    return pt;
}

int CALLBACK FoundFont(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *reinterpret_cast<bool*>(found) = true;
    return 0;
}

bool FontInstalled(const wchar_t* face) {
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(lf.lfFaceName, face, _TRUNCATE);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, FoundFont, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

// 傳統模式 text: 新細明體 if installed (it is an optional font on Windows 11).
const wchar_t* ClassicFace() {
    static const bool mingliu = FontInstalled(L"PMingLiU") || FontInstalled(L"新細明體");
    return mingliu ? L"PMingLiU" : L"Microsoft JhengHei UI";
}

COLORREF ToColorRef(const D2D1_COLOR_F& c) {
    return RGB(static_cast<int>(c.r * 255 + 0.5f), static_cast<int>(c.g * 255 + 0.5f),
               static_cast<int>(c.b * 255 + 0.5f));
}

// Mixes a translucent colour onto the background, for GDI.
COLORREF Blend(const D2D1_COLOR_F& c, const D2D1_COLOR_F& back) {
    D2D1_COLOR_F m = {c.r * c.a + back.r * (1 - c.a), c.g * c.a + back.g * (1 - c.a), c.b * c.a + back.b * (1 - c.a), 1};
    return ToColorRef(m);
}

int TextWidth(HDC dc, const std::wstring& s) {
    if (s.empty()) {
        return 0;
    }
    SIZE size = {};
    GetTextExtentPoint32W(dc, s.c_str(), static_cast<int>(s.size()), &size);
    return size.cx;
}

int Height(const RECT& r) { return r.bottom - r.top; }

void Fill(HDC dc, const RECT& r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void Frame(HDC dc, const RECT& r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FrameRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

bool Inside(const RECT& r, POINT pt) { return PtInRect(&r, pt) != FALSE; }

// Windows 11 rounds popups and gives them a coloured border; the classic
// look is square, with its own 3D edge.
void SetClassicFrame(HWND hwnd, bool classic) {
    DWM_WINDOW_CORNER_PREFERENCE corner = classic ? DWMWCP_DONOTROUND : DWMWCP_ROUNDSMALL;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    if (classic) {
        COLORREF none = DWMWA_COLOR_NONE;
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &none, sizeof(none));
    }
}

}  // namespace

void UnregisterCandidateWindowClass() {
    if (g_classRegistered.exchange(false)) {
        UnregisterClassW(kWindowClass, g_hInstance);
    }
    if (g_readingClassRegistered.exchange(false)) {
        UnregisterClassW(kReadingClass, g_hInstance);
    }
    if (g_balloonClassRegistered.exchange(false)) {
        UnregisterClassW(kBalloonClass, g_hInstance);
    }
}

CandidateUI::CandidateUI(TextService* owner) : owner_(owner) { DllAddRef(); }

CandidateUI::~CandidateUI() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
    }
    if (readingHwnd_) {
        DestroyWindow(readingHwnd_);
    }
    if (balloonHwnd_) {
        DestroyWindow(balloonHwnd_);
    }
    if (classicFont_) {
        DeleteObject(classicFont_);
    }
    DllRelease();
}

// ---------------------------------------------------------------------------
// IUnknown / ITfUIElement / ITfCandidateListUIElement(Behavior)

STDMETHODIMP CandidateUI::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) {
        return E_INVALIDARG;
    }
    if (riid == IID_IUnknown || riid == IID_ITfUIElement || riid == IID_ITfCandidateListUIElement ||
        riid == IID_ITfCandidateListUIElementBehavior) {
        *ppv = static_cast<ITfCandidateListUIElementBehavior*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CandidateUI::AddRef() { return ++refs_; }

STDMETHODIMP_(ULONG) CandidateUI::Release() {
    ULONG r = --refs_;
    if (r == 0) {
        delete this;
    }
    return r;
}

STDMETHODIMP CandidateUI::GetDescription(BSTR* pbstrDescription) {
    if (!pbstrDescription) {
        return E_INVALIDARG;
    }
    *pbstrDescription = SysAllocString(L"NovaChangJie candidate list");
    return *pbstrDescription ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CandidateUI::GetGUID(GUID* pguid) {
    if (!pguid) {
        return E_INVALIDARG;
    }
    *pguid = GUID_NovaCandidateUIElement;
    return S_OK;
}

STDMETHODIMP CandidateUI::Show(BOOL bShow) {
    showOwnWindow_ = bShow != FALSE;
    if (showOwnWindow_) {
        ShowWindowIfAllowed();
    } else {
        HideWindow();
    }
    UpdateBalloon();
    UpdateReading();
    return S_OK;
}

STDMETHODIMP CandidateUI::IsShown(BOOL* pbShow) {
    if (!pbShow) {
        return E_INVALIDARG;
    }
    *pbShow = hwnd_ && IsWindowVisible(hwnd_);
    return S_OK;
}

STDMETHODIMP CandidateUI::GetUpdatedFlags(DWORD* pdwFlags) {
    if (!pdwFlags) {
        return E_INVALIDARG;
    }
    *pdwFlags = TF_CLUIE_DOCUMENTMGR | TF_CLUIE_COUNT | TF_CLUIE_SELECTION | TF_CLUIE_STRING |
                TF_CLUIE_PAGEINDEX | TF_CLUIE_CURRENTPAGE;
    return S_OK;
}

STDMETHODIMP CandidateUI::GetDocumentMgr(ITfDocumentMgr** ppdim) {
    if (!ppdim) {
        return E_INVALIDARG;
    }
    *ppdim = documentMgr_.Get();
    if (*ppdim) {
        (*ppdim)->AddRef();
    }
    return *ppdim ? S_OK : E_FAIL;
}

STDMETHODIMP CandidateUI::GetCount(UINT* puCount) {
    if (!puCount) {
        return E_INVALIDARG;
    }
    *puCount = static_cast<UINT>(all_.size());
    return S_OK;
}

STDMETHODIMP CandidateUI::GetSelection(UINT* puIndex) {
    if (!puIndex) {
        return E_INVALIDARG;
    }
    *puIndex = static_cast<UINT>(selection_);
    return S_OK;
}

STDMETHODIMP CandidateUI::GetString(UINT uIndex, BSTR* pstr) {
    if (!pstr) {
        return E_INVALIDARG;
    }
    *pstr = nullptr;
    if (uIndex >= all_.size()) {
        return E_INVALIDARG;
    }
    *pstr = SysAllocStringLen(all_[uIndex].c_str(), static_cast<UINT>(all_[uIndex].size()));
    return *pstr ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CandidateUI::GetPageIndex(UINT* pIndex, UINT uSize, UINT* puPageCnt) {
    if (!puPageCnt) {
        return E_INVALIDARG;
    }
    *puPageCnt = static_cast<UINT>(pageCount_);
    if (pIndex) {
        if (uSize < pageCount_) {
            return E_NOT_SUFFICIENT_BUFFER;
        }
        for (size_t i = 0; i < pageCount_; ++i) {
            pIndex[i] = static_cast<UINT>(i * pageSize_);
        }
    }
    return S_OK;
}

STDMETHODIMP CandidateUI::SetPageIndex(UINT*, UINT) { return E_NOTIMPL; }  // Fixed page size.

STDMETHODIMP CandidateUI::GetCurrentPage(UINT* puPage) {
    if (!puPage) {
        return E_INVALIDARG;
    }
    *puPage = pageSize_ ? static_cast<UINT>(selection_ / pageSize_) : 0;
    return S_OK;
}

STDMETHODIMP CandidateUI::SetSelection(UINT nIndex) {
    if (!owner_ || nIndex >= all_.size()) {
        return E_INVALIDARG;
    }
    owner_->SetCandidateSelection(nIndex);
    return S_OK;
}

STDMETHODIMP CandidateUI::Finalize() {
    if (!owner_) {
        return E_FAIL;
    }
    ComPtr<CandidateUI> keep(this);
    owner_->SelectCandidate(selection_);
    return S_OK;
}

STDMETHODIMP CandidateUI::Abort() {
    if (!owner_) {
        return E_FAIL;
    }
    ComPtr<CandidateUI> keep(this);
    owner_->CancelComposition();
    return S_OK;
}

// ---------------------------------------------------------------------------
// Updates from the text service

void CandidateUI::SetOptions(const Options& options) {
    if (options.traditionalLook != options_.traditionalLook) {
        HideWindow();
        HideReading();
        if (hwnd_) {
            SetClassicFrame(hwnd_, options.traditionalLook);
        }
    }
    options_ = options;
    if (formatFontSize_ != static_cast<float>(options_.fontSize)) {
        textFormat_.Reset();
        labelFormat_.Reset();
        hintFormat_.Reset();
    }
}

void CandidateUI::Update(const Engine& engine, const RECT* anchor, ITfContext* context) {
    if (!owner_) {
        return;
    }
    if (anchor) {
        anchor_ = *anchor;
        haveAnchor_ = true;
    }
    prefixMenu_ = engine.InPrefixMenu();
    if (!prefixMenu_) {
        balloonDismissed_ = false;
    }
    reading_.clear();
    readingFailed_ = false;
    if (options_.traditionalLook) {
        std::u16string reading = engine.ReadingText();
        reading_.assign(reading.begin(), reading.end());
        if (reading_.empty() && !failedReading_.empty()) {
            reading_ = failedReading_;
            readingFailed_ = true;
        }
    }
    if (!engine.CandidatesVisible()) {
        EndElement();
        HideWindow();
        all_.clear();
        page_.clear();
        haveAnchor_ = anchor != nullptr;
        UpdateBalloon();
        UpdateReading();
        return;
    }

    const auto& candidates = engine.Candidates();
    all_.clear();
    all_.reserve(candidates.size());
    for (const Candidate& c : candidates) {
        all_.emplace_back(reinterpret_cast<const wchar_t*>(c.text.c_str()), c.text.size());
    }
    selection_ = engine.Selection();
    pageSize_ = engine.PageSize();
    pageStart_ = engine.PageStart();
    pageCount_ = engine.PageCount();

    page_.clear();
    for (size_t i = pageStart_; i < candidates.size() && i < pageStart_ + pageSize_; ++i) {
        Item item;
        const std::u16string& label = candidates[i].label;
        item.label = label.empty() ? std::to_wstring(i - pageStart_ + 1)
                                   : std::wstring(reinterpret_cast<const wchar_t*>(label.c_str()), label.size());
        item.text = all_[i];
        for (char c : candidates[i].hint) {
            item.hint += options_.showLetters ? static_cast<wchar_t>(c) : static_cast<wchar_t>(Engine::RadicalFor(c));
        }
        page_.push_back(std::move(item));
    }

    documentMgr_.Reset();
    if (context) {
        context->GetDocumentMgr(&documentMgr_);
    }

    ComPtr<ITfUIElementMgr> mgr;
    if (owner_->ThreadMgr()) {
        owner_->ThreadMgr()->QueryInterface(IID_PPV_ARGS(&mgr));
    }
    if (!elementBegun_) {
        BOOL show = TRUE;
        elementId_ = static_cast<DWORD>(-1);
        if (mgr && FAILED(mgr->BeginUIElement(this, &show, &elementId_))) {
            elementId_ = static_cast<DWORD>(-1);
            show = TRUE;
        }
        elementBegun_ = true;
        showOwnWindow_ = show != FALSE;
    } else if (mgr && elementId_ != static_cast<DWORD>(-1)) {
        mgr->UpdateUIElement(elementId_);
    }
    ShowWindowIfAllowed();
    UpdateBalloon();
    UpdateReading();
}

void CandidateUI::Move(const RECT& anchor) {
    anchor_ = anchor;
    haveAnchor_ = true;
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        PositionWindow();
    }
    UpdateBalloon();
    UpdateReading();
}

void CandidateUI::SetThreadFocus(bool focused) {
    threadFocused_ = focused;
    if (focused) {
        ShowWindowIfAllowed();
    } else {
        HideWindow();
    }
    UpdateBalloon();
    UpdateReading();
}

void CandidateUI::EndElement() {
    if (!elementBegun_) {
        return;
    }
    elementBegun_ = false;
    if (elementId_ != static_cast<DWORD>(-1) && owner_ && owner_->ThreadMgr()) {
        ComPtr<ITfUIElementMgr> mgr;
        if (SUCCEEDED(owner_->ThreadMgr()->QueryInterface(IID_PPV_ARGS(&mgr)))) {
            mgr->EndUIElement(elementId_);
        }
    }
    elementId_ = static_cast<DWORD>(-1);
}

void CandidateUI::Destroy() {
    EndElement();
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    if (readingHwnd_) {
        DestroyWindow(readingHwnd_);
        readingHwnd_ = nullptr;
    }
    if (balloonHwnd_) {
        DestroyWindow(balloonHwnd_);
        balloonHwnd_ = nullptr;
    }
    DiscardDeviceResources();
    documentMgr_.Reset();
    owner_ = nullptr;
}

// ---------------------------------------------------------------------------
// Window

bool CandidateUI::EnsureWindow() {
    if (hwnd_) {
        return true;
    }
    if (!g_classRegistered.load()) {
        WNDCLASSEXW wc = {sizeof(wc)};
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = WndProc;
        wc.hInstance = g_hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kWindowClass;
        if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            g_classRegistered = true;
        }
    }
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kWindowClass, L"", WS_POPUP, 0, 0,
                            1, 1, nullptr, nullptr, g_hInstance, this);
    if (!hwnd_) {
        return false;
    }
    // Windows 11: rounded corners and a theme-matched border (ignored on 10).
    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUNDSMALL;
    dwmRounded_ = SUCCEEDED(DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner)));
    if (options_.traditionalLook) {
        SetClassicFrame(hwnd_, true);
    }
    return true;
}

float CandidateUI::Scale() const {
    UINT dpi = hwnd_ ? GetDpiForWindow(hwnd_) : 96;
    return (dpi ? dpi : 96) / 96.0f;
}

bool CandidateUI::EnsureTextFormats() {
    if (!dwrite_ &&
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return false;
    }
    if (textFormat_) {
        return true;
    }
    float size = static_cast<float>(options_.fontSize);
    auto make = [&](const wchar_t* family, float px, ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dwrite_->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, px, L"zh-TW", &out))) {
            return false;
        }
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };
    if (!make(L"Microsoft JhengHei UI", size, textFormat_) ||
        !make(L"Segoe UI Variable Text", std::round(size * 0.72f), labelFormat_) ||
        !make(L"Microsoft JhengHei UI", std::round(size * 0.68f), hintFormat_)) {
        textFormat_.Reset();
        return false;
    }
    formatFontSize_ = size;
    return true;
}

void CandidateUI::LayoutItems() {
    if (!EnsureTextFormats()) {
        return;
    }
    const float rowH = std::ceil(options_.fontSize * 1.75f);
    const bool vertical = options_.layout == CandidateLayout::Vertical;
    float maxLabel = 0, maxText = 0, maxHint = 0;
    for (Item& it : page_) {
        it.labelWidth = MeasureWidth(dwrite_.Get(), labelFormat_.Get(), it.label);
        it.textWidth = MeasureWidth(dwrite_.Get(), textFormat_.Get(), it.text);
        it.hintWidth = MeasureWidth(dwrite_.Get(), hintFormat_.Get(), it.hint);
        maxLabel = std::max(maxLabel, it.labelWidth);
        maxText = std::max(maxText, it.textWidth);
        maxHint = std::max(maxHint, it.hintWidth);
    }
    const bool paged = pageCount_ > 1;
    if (vertical) {
        float rowW = 12 + maxLabel + kGap + std::max(maxText, options_.fontSize * 2.0f) +
                     (maxHint > 0 ? kGap + maxHint : 0) + 12;
        float y = kPadding;
        for (Item& it : page_) {
            it.rect = D2D1::RectF(kPadding, y, kPadding + rowW, y + rowH);
            y += rowH;
        }
        if (paged) {
            float footer = std::ceil(rowH * 0.8f);
            nextRect_ = D2D1::RectF(kPadding + rowW - kArrowWidth, y, kPadding + rowW, y + footer);
            prevRect_ = D2D1::RectF(nextRect_.left - kArrowWidth, y, nextRect_.left, y + footer);
            y += footer;
        }
        size_ = D2D1::SizeF(rowW + 2 * kPadding, y + kPadding);
    } else {
        float x = kPadding;
        for (Item& it : page_) {
            float w = 8 + it.labelWidth + 5 + it.textWidth + (it.hintWidth > 0 ? 5 + it.hintWidth : 0) + 8;
            it.rect = D2D1::RectF(x, kPadding, x + w, kPadding + rowH);
            x += w;
        }
        if (paged) {
            prevRect_ = D2D1::RectF(x + 4, kPadding, x + 4 + kArrowWidth, kPadding + rowH);
            nextRect_ = D2D1::RectF(prevRect_.right, kPadding, prevRect_.right + kArrowWidth, kPadding + rowH);
            x = nextRect_.right;
        }
        size_ = D2D1::SizeF(x + kPadding, rowH + 2 * kPadding);
    }
    if (!paged) {
        prevRect_ = nextRect_ = D2D1::RectF();
    }
}

void CandidateUI::PositionWindow() {
    if (!hwnd_) {
        return;
    }
    for (int pass = 0; pass < 2; ++pass) {
        const float s = Scale();
        const int w = static_cast<int>(std::ceil(size_.width * s));
        const int h = static_cast<int>(std::ceil(size_.height * s));

        const POINT pt = PopupPosition(haveAnchor_, anchor_, w, h);
        SetWindowPos(hwnd_, HWND_TOPMOST, pt.x, pt.y, w, h, SWP_NOACTIVATE);
        if (Scale() == s) {
            break;  // Moved to a monitor with another DPI: redo.
        }
        if (options_.traditionalLook) {
            LayoutClassic();  // Measured in pixels.
        }
    }
    if (target_) {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        float dpi = Scale() * 96.0f;
        target_->SetDpi(dpi, dpi);
        target_->Resize(D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top));
    }
}

void CandidateUI::ShowWindowIfAllowed() {
    // 傳統模式 shows a balloon, not a list, for the ` key.
    if (!showOwnWindow_ || !threadFocused_ || page_.empty() || !elementBegun_ || prefixMenu_) {
        HideWindow();
        return;
    }
    if (!EnsureWindow()) {
        return;
    }
    if (options_.traditionalLook) {
        LayoutClassic();
    } else {
        LayoutItems();
    }
    PositionWindow();
    if (!IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
}

void CandidateUI::HideWindow() {
    if (hwnd_ && IsWindowVisible(hwnd_)) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

// ---------------------------------------------------------------------------
// Rendering

CandidateUI::Palette CandidateUI::CurrentPalette() const {
    Palette p;
    if (HighContrast()) {
        p.background = FromColorRef(GetSysColor(COLOR_WINDOW));
        p.border = FromColorRef(GetSysColor(COLOR_WINDOWTEXT));
        p.text = p.secondary = p.hint = FromColorRef(GetSysColor(COLOR_WINDOWTEXT));
        p.selection = FromColorRef(GetSysColor(COLOR_HIGHLIGHT));
        p.selectedText = FromColorRef(GetSysColor(COLOR_HIGHLIGHTTEXT));
        p.accent = p.selectedText;
        return p;
    }
    const bool dark = AppsUseDarkTheme();
    if (dark) {
        p.background = Rgb(0x2C2C2C);
        p.border = Rgb(0x454545);
        p.text = p.selectedText = Rgb(0xFFFFFF);
        p.secondary = Rgb(0xC8C8C8);
        p.hint = Rgb(0x9D9D9D);
        p.selection = Rgb(0xFFFFFF, 0.085f);
    } else {
        p.background = Rgb(0xF9F9F9);
        p.border = Rgb(0xDADADA);
        p.text = p.selectedText = Rgb(0x1A1A1A);
        p.secondary = Rgb(0x5C5C5C);
        p.hint = Rgb(0x8B8B8B);
        p.selection = Rgb(0x000000, 0.06f);
    }
    p.accent = AccentColor(dark);
    return p;
}

bool CandidateUI::EnsureDeviceResources() {
    if (target_) {
        return true;
    }
    if (!d2d_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()))) {
        return false;
    }
    RECT rc;
    GetClientRect(hwnd_, &rc);
    float dpi = Scale() * 96.0f;
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_UNKNOWN), dpi, dpi);
    return SUCCEEDED(d2d_->CreateHwndRenderTarget(
        props, D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top)),
        &target_));
}

void CandidateUI::DiscardDeviceResources() { target_.Reset(); }

void CandidateUI::Render() {
    if (!hwnd_ || page_.empty() || !EnsureTextFormats() || !EnsureDeviceResources()) {
        return;
    }
    const Palette p = CurrentPalette();
    const bool vertical = options_.layout == CandidateLayout::Vertical;

    // Keep the DWM border in step with the theme (Windows 11).
    COLORREF border = RGB(static_cast<int>(p.border.r * 255), static_cast<int>(p.border.g * 255),
                          static_cast<int>(p.border.b * 255));
    DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &border, sizeof(border));

    target_->BeginDraw();
    target_->Clear(p.background);
    ComPtr<ID2D1SolidColorBrush> brush;
    target_->CreateSolidColorBrush(p.text, &brush);
    if (!brush) {
        target_->EndDraw();
        return;
    }
    if (!dwmRounded_) {
        brush->SetColor(p.border);
        target_->DrawRectangle(D2D1::RectF(0.5f, 0.5f, size_.width - 0.5f, size_.height - 0.5f), brush.Get());
    }

    for (size_t i = 0; i < page_.size(); ++i) {
        const Item& it = page_[i];
        const bool selected = pageStart_ + i == selection_;
        D2D1_RECT_F r = it.rect;
        if (selected) {
            brush->SetColor(p.selection);
            target_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(r.left + 1, r.top + 1, r.right - 1, r.bottom - 1), 4, 4), brush.Get());
            brush->SetColor(p.accent);
            float cy = (r.top + r.bottom) / 2, ph = (r.bottom - r.top) * 0.42f;
            if (vertical) {
                target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(r.left + 3, cy - ph / 2, r.left + 6, cy + ph / 2), 1.5f, 1.5f), brush.Get());
            } else {
                target_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF((r.left + r.right) / 2 - 8, r.bottom - 4, (r.left + r.right) / 2 + 8, r.bottom - 1.5f), 1.5f, 1.5f), brush.Get());
            }
        }
        float x = r.left + (vertical ? 12.0f : 8.0f);
        brush->SetColor(selected ? p.selectedText : p.secondary);
        target_->DrawText(it.label.c_str(), static_cast<UINT32>(it.label.size()), labelFormat_.Get(),
                          D2D1::RectF(x, r.top, x + it.labelWidth + 1, r.bottom), brush.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        x += vertical ? 0 : it.labelWidth + 5;
        if (vertical) {
            float labelColumn = 0;
            for (const Item& o : page_) {
                labelColumn = std::max(labelColumn, o.labelWidth);
            }
            x += labelColumn + kGap;
        }
        brush->SetColor(selected ? p.selectedText : p.text);
        target_->DrawText(it.text.c_str(), static_cast<UINT32>(it.text.size()), textFormat_.Get(),
                          D2D1::RectF(x, r.top, x + it.textWidth + 1, r.bottom), brush.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        if (!it.hint.empty()) {
            x += it.textWidth + (vertical ? kGap : 5.0f);
            brush->SetColor(p.hint);
            target_->DrawText(it.hint.c_str(), static_cast<UINT32>(it.hint.size()), hintFormat_.Get(),
                              D2D1::RectF(x, r.top, x + it.hintWidth + 1, r.bottom), brush.Get());
        }
    }

    if (pageCount_ > 1) {
        const size_t page = pageSize_ ? selection_ / pageSize_ : 0;
        std::wstring counter = std::to_wstring(page + 1) + L"/" + std::to_wstring(pageCount_);
        float cw = MeasureWidth(dwrite_.Get(), labelFormat_.Get(), counter);
        brush->SetColor(p.hint);
        if (vertical) {
            target_->DrawText(counter.c_str(), static_cast<UINT32>(counter.size()), labelFormat_.Get(),
                              D2D1::RectF(prevRect_.left - cw - 4, prevRect_.top, prevRect_.left, prevRect_.bottom),
                              brush.Get());
        }
        brush->SetColor(page > 0 ? p.secondary : p.hint);
        target_->DrawText(L"‹", 1, textFormat_.Get(),
                          D2D1::RectF(prevRect_.left + 6, prevRect_.top, prevRect_.right, prevRect_.bottom), brush.Get());
        brush->SetColor(page + 1 < pageCount_ ? p.secondary : p.hint);
        target_->DrawText(L"›", 1, textFormat_.Get(),
                          D2D1::RectF(nextRect_.left + 6, nextRect_.top, nextRect_.right, nextRect_.bottom), brush.Get());
    }

    if (target_->EndDraw() == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
    }
}

void CandidateUI::OnClick(POINT pt) {
    if (!owner_) {
        return;
    }
    ComPtr<CandidateUI> keep(this);
    const float s = Scale();
    const float x = pt.x / s, y = pt.y / s;
    auto inside = [&](const D2D1_RECT_F& r) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; };
    if (pageCount_ > 1 && inside(prevRect_)) {
        owner_->ChangePage(-1);
        return;
    }
    if (pageCount_ > 1 && inside(nextRect_)) {
        owner_->ChangePage(1);
        return;
    }
    for (size_t i = 0; i < page_.size(); ++i) {
        if (inside(page_[i].rect)) {
            owner_->SelectCandidate(pageStart_ + i);
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// 傳統模式: classic gray candidate list and reading box (GDI, device pixels)

HFONT CandidateUI::ClassicFont(UINT dpi) {
    if (classicFont_ && classicFontDpi_ == dpi && classicFontSize_ == options_.fontSize) {
        return classicFont_;
    }
    if (classicFont_) {
        DeleteObject(classicFont_);
    }
    LOGFONTW lf = {};
    lf.lfHeight = -MulDiv(static_cast<int>(options_.fontSize), static_cast<int>(dpi), 96);
    lf.lfWeight = FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, ClassicFace());
    classicFont_ = CreateFontIndirectW(&lf);
    classicFontDpi_ = dpi;
    classicFontSize_ = options_.fontSize;
    return classicFont_;
}

void CandidateUI::LayoutClassic() {
    if (!hwnd_) {
        return;
    }
    const UINT dpi = GetDpiForWindow(hwnd_) ? GetDpiForWindow(hwnd_) : 96;
    const auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    HDC dc = GetDC(hwnd_);
    HGDIOBJ old = SelectObject(dc, ClassicFont(dpi));
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);

    const int edge = px(2);
    const int pad = px(4);
    const int rowH = tm.tmHeight + px(4);
    int labelW = 0, textW = TextWidth(dc, L"國"), hintW = 0;
    for (const Item& it : page_) {
        labelW = std::max(labelW, TextWidth(dc, it.label));
        textW = std::max(textW, TextWidth(dc, it.text));
        hintW = std::max(hintW, TextWidth(dc, it.hint));
    }
    const std::wstring title = reading_.empty() ? kClassicTitle : reading_;
    const bool paged = pageCount_ > 1;
    const int sbW = paged ? GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) : 0;
    const int arrowH = GetSystemMetricsForDpi(SM_CYVSCROLL, dpi);
    const int listW = pad + labelW + px(10) + textW + (hintW ? px(10) + hintW : 0) + pad + px(8);
    const int contentW = std::max(listW + sbW, TextWidth(dc, title) + 2 * pad);
    // A paged list keeps the height of a full page, so the scroll bar has room.
    size_t rows = paged ? std::max(page_.size(), pageSize_) : page_.size();
    if (paged) {
        rows = std::max<size_t>(rows, 4);
    }

    classicPad_ = pad;
    classicLabelWidth_ = labelW;
    classicTextWidth_ = textW;
    classicTitle_ = {edge, edge, edge + contentW, edge + rowH};
    const int top = classicTitle_.bottom + 1;  // 1px line under the title.
    const int listH = static_cast<int>(rows) * rowH;
    classicList_ = {edge, top, edge + contentW - sbW, top + listH};
    classicRows_.clear();
    for (size_t i = 0; i < page_.size(); ++i) {
        classicRows_.push_back({classicList_.left, top + static_cast<int>(i) * rowH, classicList_.right,
                                top + static_cast<int>(i + 1) * rowH});
    }
    if (paged) {
        const int right = edge + contentW;
        classicMore_ = {right - sbW, top + listH - rowH, right, top + listH};
        const RECT bar = {right - sbW, top, right, classicMore_.top};
        classicUp_ = {bar.left, bar.top, bar.right, bar.top + arrowH};
        classicDown_ = {bar.left, bar.bottom - arrowH, bar.right, bar.bottom};
        classicTrack_ = {bar.left, classicUp_.bottom, bar.right, classicDown_.top};
        const int trackH = std::max(0, Height(classicTrack_));
        const int thumbH = std::min(trackH, std::max(px(8), trackH / static_cast<int>(pageCount_)));
        const size_t page = pageSize_ ? selection_ / pageSize_ : 0;
        const int thumbTop =
            classicTrack_.top + (trackH - thumbH) * static_cast<int>(page) / static_cast<int>(pageCount_ - 1);
        classicThumb_ = {bar.left, thumbTop, bar.right, thumbTop + thumbH};
    } else {
        classicMore_ = classicUp_ = classicDown_ = classicTrack_ = classicThumb_ = {};
    }
    const float s = dpi / 96.0f;
    size_ = D2D1::SizeF((contentW + 2 * edge) / s, (top + listH + edge) / s);

    SelectObject(dc, old);
    ReleaseDC(hwnd_, dc);
}

void CandidateUI::RenderClassic(HDC hdc) {
    if (!hwnd_ || page_.empty()) {
        return;
    }
    RECT client;
    GetClientRect(hwnd_, &client);
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bitmap = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    if (!dc || !bitmap) {
        if (bitmap) {
            DeleteObject(bitmap);
        }
        if (dc) {
            DeleteDC(dc);
        }
        return;
    }
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const UINT dpi = GetDpiForWindow(hwnd_) ? GetDpiForWindow(hwnd_) : 96;
    HGDIOBJ oldFont = SelectObject(dc, ClassicFont(dpi));
    SetBkMode(dc, TRANSPARENT);

    const bool hc = HighContrast();
    const COLORREF face = GetSysColor(COLOR_BTNFACE);
    const COLORREF window = GetSysColor(COLOR_WINDOW);
    const COLORREF text = GetSysColor(COLOR_WINDOWTEXT);
    const COLORREF gray = GetSysColor(COLOR_GRAYTEXT);
    const COLORREF selFill = hc ? GetSysColor(COLOR_HIGHLIGHT) : RGB(0xC1, 0xD2, 0xEE);
    const COLORREF selBorder = hc ? GetSysColor(COLOR_HIGHLIGHT) : RGB(0x31, 0x6A, 0xC5);
    const COLORREF selText = hc ? GetSysColor(COLOR_HIGHLIGHTTEXT) : text;

    Fill(dc, client, face);
    RECT frame = client;
    DrawEdge(dc, &frame, EDGE_RAISED, BF_RECT);

    // Title: the radicals being typed, or 候選字.
    const std::wstring title = reading_.empty() ? kClassicTitle : reading_;
    RECT titleRect = classicTitle_;
    titleRect.left += classicPad_;
    SetTextColor(dc, reading_.empty() || hc || !options_.useCodeColors ? GetSysColor(COLOR_BTNTEXT)
                                                                       : static_cast<COLORREF>(options_.codeColor));
    DrawTextW(dc, title.c_str(), static_cast<int>(title.size()), &titleRect,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    Fill(dc, {classicTitle_.left, classicTitle_.bottom, classicTitle_.right, classicTitle_.bottom + 1},
         GetSysColor(COLOR_BTNSHADOW));

    Fill(dc, classicList_, window);
    for (size_t i = 0; i < page_.size() && i < classicRows_.size(); ++i) {
        const Item& it = page_[i];
        const RECT& row = classicRows_[i];
        const bool selected = pageStart_ + i == selection_;
        if (selected) {
            RECT r = row;
            InflateRect(&r, -1, 0);
            Fill(dc, r, selFill);
            Frame(dc, r, selBorder);
        }
        RECT r = row;
        r.left += classicPad_;
        SetTextColor(dc, selected ? selText : text);
        DrawTextW(dc, it.label.c_str(), static_cast<int>(it.label.size()), &r,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        r.left += classicLabelWidth_ + MulDiv(10, static_cast<int>(dpi), 96);
        DrawTextW(dc, it.text.c_str(), static_cast<int>(it.text.size()), &r,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        if (!it.hint.empty()) {
            r.left += classicTextWidth_ + MulDiv(10, static_cast<int>(dpi), 96);
            SetTextColor(dc, selected ? selText : gray);
            DrawTextW(dc, it.hint.c_str(), static_cast<int>(it.hint.size()), &r,
                      DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        }
    }

    if (pageCount_ > 1) {
        const size_t page = pageSize_ ? selection_ / pageSize_ : 0;
        const bool first = page == 0, last = page + 1 >= pageCount_;
        HTHEME theme = hc ? nullptr : OpenThemeDataForDpi(hwnd_, L"SCROLLBAR", dpi);
        if (theme) {
            DrawThemeBackground(theme, dc, SBP_ARROWBTN, first ? ABS_UPDISABLED : ABS_UPNORMAL, &classicUp_, nullptr);
            DrawThemeBackground(theme, dc, SBP_ARROWBTN, last ? ABS_DOWNDISABLED : ABS_DOWNNORMAL, &classicDown_,
                                nullptr);
            DrawThemeBackground(theme, dc, SBP_UPPERTRACKVERT, SCRBS_NORMAL, &classicTrack_, nullptr);
            DrawThemeBackground(theme, dc, SBP_THUMBBTNVERT, SCRBS_NORMAL, &classicThumb_, nullptr);
            CloseThemeData(theme);
        } else {
            RECT r = classicUp_;
            DrawFrameControl(dc, &r, DFC_SCROLL, DFCS_SCROLLUP | (first ? DFCS_INACTIVE : 0));
            r = classicDown_;
            DrawFrameControl(dc, &r, DFC_SCROLL, DFCS_SCROLLDOWN | (last ? DFCS_INACTIVE : 0));
            Fill(dc, classicTrack_, GetSysColor(COLOR_SCROLLBAR));
            r = classicThumb_;
            Fill(dc, r, face);
            DrawEdge(dc, &r, EDGE_RAISED, BF_RECT);
        }
        // 》 next page (wraps to the first).
        RECT more = classicMore_;
        Fill(dc, more, face);
        SetTextColor(dc, hc ? GetSysColor(COLOR_BTNTEXT) : RGB(0x1F, 0x3F, 0x9F));
        DrawTextW(dc, L"»", 1, &more, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    }

    BitBlt(hdc, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void CandidateUI::OnClickClassic(POINT pt) {
    if (!owner_) {
        return;
    }
    ComPtr<CandidateUI> keep(this);
    if (pageCount_ > 1) {
        const long page = pageSize_ ? static_cast<long>(selection_ / pageSize_) : 0;
        const long last = static_cast<long>(pageCount_) - 1;
        if (Inside(classicUp_, pt) || (Inside(classicTrack_, pt) && pt.y < classicThumb_.top)) {
            if (page > 0) {
                owner_->ChangePage(-1);
            }
            return;
        }
        if (Inside(classicDown_, pt) || (Inside(classicTrack_, pt) && pt.y >= classicThumb_.bottom)) {
            if (page < last) {
                owner_->ChangePage(1);
            }
            return;
        }
        if (Inside(classicMore_, pt)) {
            owner_->ChangePage(page < last ? 1 : -page);
            return;
        }
    }
    for (size_t i = 0; i < classicRows_.size() && i < page_.size(); ++i) {
        if (Inside(classicRows_[i], pt)) {
            owner_->SelectCandidate(pageStart_ + i);
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// Balloon tip for the ` key (多功能前導字元鍵): a classic balloon with a
// tail in 傳統模式, otherwise a Windows 11 style card under the caret.

void CandidateUI::UpdateBalloon() {
    const bool show = prefixMenu_ && !balloonDismissed_ && !page_.empty() && elementBegun_ && showOwnWindow_ &&
                      threadFocused_ && owner_;
    if (!show) {
        HideBalloon();
        return;
    }
    if (!balloonHwnd_) {
        if (!g_balloonClassRegistered.load()) {
            WNDCLASSEXW wc = {sizeof(wc)};
            wc.lpfnWndProc = BalloonWndProc;
            wc.hInstance = g_hInstance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kBalloonClass;
            if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
                g_balloonClassRegistered = true;
            }
        }
        balloonHwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kBalloonClass, L"",
                                       WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_hInstance, this);
        if (!balloonHwnd_) {
            return;
        }
    }
    const bool classic = options_.traditionalLook;
    SetClassicFrame(balloonHwnd_, classic);

    // Measures and places the balloon for the DPI of the monitor it is on.
    // Moving it to a monitor with another DPI means measuring again.
    const auto place = [&](UINT dpi) {
        const auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
        HDC dc = GetDC(balloonHwnd_);
        SIZE body = {};
        LayoutBalloon(dc, dpi, &body);
        ReleaseDC(balloonHwnd_, dc);

        if (!classic) {
            balloonTailH_ = 0;
            balloonTailTop_ = false;
            const POINT pt = PopupPosition(haveAnchor_, anchor_, body.cx, body.cy);
            SetWindowRgn(balloonHwnd_, nullptr, FALSE);
            SetWindowPos(balloonHwnd_, HWND_TOPMOST, pt.x, pt.y, body.cx, body.cy, SWP_NOACTIVATE);
            return;
        }

        // The tail points at the caret from above or below the body.
        balloonTailH_ = px(14);
        const int w = body.cx, h = body.cy + balloonTailH_;
        POINT caret;
        LONG caretTop;
        if (haveAnchor_) {
            caret = {anchor_.left, anchor_.bottom};
            caretTop = anchor_.top;
        } else {
            POINT pt = PopupPosition(false, anchor_, 0, 0);
            caret = {pt.x, pt.y - 2};
            caretTop = caret.y - px(20);
        }
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(caret, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT& work = mi.rcWork;
        balloonTailTop_ = caret.y + h <= work.bottom;
        const int y = balloonTailTop_ ? caret.y : caretTop - h;
        int x = caret.x - px(24);
        x = std::max(static_cast<int>(work.left), std::min(x, static_cast<int>(work.right) - w));
        balloonTailX_ = std::clamp(static_cast<int>(caret.x - x), px(12), w - px(12));

        // Rounded body plus the tail, as the window's shape.
        const int bodyTop = balloonTailTop_ ? balloonTailH_ : 0;
        const int bodyBottom = bodyTop + body.cy;
        const int radius = px(12);
        HRGN rgn = CreateRoundRectRgn(0, bodyTop, w, bodyBottom, radius, radius);
        const int baseY = balloonTailTop_ ? bodyTop + 1 : bodyBottom - 1;
        const int tipY = balloonTailTop_ ? 0 : h - 1;
        const int baseX = std::clamp(balloonTailX_ + px(2), px(10), w - px(30));
        POINT tail[3] = {{balloonTailX_, tipY}, {baseX, baseY}, {baseX + px(16), baseY}};
        HRGN tailRgn = CreatePolygonRgn(tail, 3, WINDING);
        CombineRgn(rgn, rgn, tailRgn, RGN_OR);
        DeleteObject(tailRgn);
        SetWindowPos(balloonHwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
        SetWindowRgn(balloonHwnd_, rgn, TRUE);  // The window owns rgn now.
    };
    for (int pass = 0; pass < 2; ++pass) {
        const UINT dpi = GetDpiForWindow(balloonHwnd_) ? GetDpiForWindow(balloonHwnd_) : 96;
        place(dpi);
        if (GetDpiForWindow(balloonHwnd_) == dpi) {
            break;
        }
    }
    if (!IsWindowVisible(balloonHwnd_)) {
        ShowWindow(balloonHwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(balloonHwnd_, nullptr, FALSE);
    UpdateWindow(balloonHwnd_);
}

void CandidateUI::HideBalloon() {
    if (balloonHwnd_ && IsWindowVisible(balloonHwnd_)) {
        ShowWindow(balloonHwnd_, SW_HIDE);
    }
}

namespace {

// 新細明體 9pt in 傳統模式, 微軟正黑體 otherwise.
HFONT BalloonFont(UINT dpi, bool bold, bool classic) {
    LOGFONTW lf = {};
    lf.lfHeight = -MulDiv(classic ? 12 : 14, static_cast<int>(dpi), 96);
    lf.lfWeight = bold ? (classic ? FW_BOLD : FW_SEMIBOLD) : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, classic ? ClassicFace() : L"Microsoft JhengHei UI");
    return CreateFontIndirectW(&lf);
}

HFONT IconFont(UINT dpi, int size) {
    static const bool fluent = FontInstalled(L"Segoe Fluent Icons");
    LOGFONTW lf = {};
    lf.lfHeight = -MulDiv(size, static_cast<int>(dpi), 96);
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    return CreateFontIndirectW(&lf);
}

}  // namespace

// Measures the body (without the tail) and places the close box and button.
void CandidateUI::LayoutBalloon(HDC dc, UINT dpi, SIZE* size) {
    const auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    const bool classic = options_.traditionalLook;
    HFONT font = BalloonFont(dpi, false, classic), bold = BalloonFont(dpi, true, classic);
    HGDIOBJ old = SelectObject(dc, bold);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    const int lineH = tm.tmHeight + px(2);
    const int icon = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    const int margin = classic ? px(12) : px(16);
    int width = icon + px(8) + TextWidth(dc, kBalloonTitle) + px(16) + icon;
    SelectObject(dc, font);
    width = std::max(width, TextWidth(dc, BalloonIntro(options_.prefixKey)));
    int keyW = 0, textW = 0;
    for (const Item& it : page_) {
        keyW = std::max(keyW, TextWidth(dc, it.label));
        textW = std::max(textW, TextWidth(dc, it.text));
    }
    width = std::max(width, px(16) + keyW + px(16) + textW);
    const int buttonW = TextWidth(dc, kBalloonButton) + px(24), buttonH = lineH + px(classic ? 8 : 12);
    width = std::max(width, buttonW);
    SelectObject(dc, old);
    DeleteObject(font);
    DeleteObject(bold);

    const int w = width + 2 * margin;
    const int titleH = std::max(icon, lineH);
    const int bodyH = margin + titleH + px(8) + lineH * (1 + static_cast<int>(page_.size())) + px(10) + buttonH + margin;
    balloonClose_ = {w - margin - icon, margin, w - margin, margin + icon};
    balloonButton_ = {(w - buttonW) / 2, bodyH - margin - buttonH, (w + buttonW) / 2, bodyH - margin};
    *size = {w, bodyH};
}

void CandidateUI::RenderBalloon(HDC hdc) {
    RECT client;
    GetClientRect(balloonHwnd_, &client);
    const UINT dpi = GetDpiForWindow(balloonHwnd_) ? GetDpiForWindow(balloonHwnd_) : 96;
    const auto px = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bitmap = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    if (!dc || !bitmap) {
        if (bitmap) {
            DeleteObject(bitmap);
        }
        if (dc) {
            DeleteDC(dc);
        }
        return;
    }
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const bool classic = options_.traditionalLook;
    const Palette p = CurrentPalette();
    const bool hc = HighContrast();
    const COLORREF back = classic ? GetSysColor(COLOR_INFOBK) : ToColorRef(p.background);
    const COLORREF text = classic ? GetSysColor(COLOR_INFOTEXT) : ToColorRef(p.text);
    Fill(dc, client, back);
    if (!classic) {
        // Windows 11 draws the rounded border; Windows 10 gets a plain one.
        COLORREF border = ToColorRef(p.border);
        if (FAILED(DwmSetWindowAttribute(balloonHwnd_, DWMWA_BORDER_COLOR, &border, sizeof(border)))) {
            Frame(dc, client, border);
        }
    }
    // Body coordinates are offset by the tail when it is on top.
    const int dy = balloonTailTop_ ? balloonTailH_ : 0;
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    if (GetWindowRgn(balloonHwnd_, rgn) != ERROR) {
        SetDCBrushColor(dc, GetSysColor(COLOR_WINDOWFRAME));
        FrameRgn(dc, rgn, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)), 1, 1);
    }
    DeleteObject(rgn);

    HFONT font = BalloonFont(dpi, false, classic), bold = BalloonFont(dpi, true, classic);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    HGDIOBJ oldFont = SelectObject(dc, bold);
    TEXTMETRICW tm = {};
    GetTextMetricsW(dc, &tm);
    const int lineH = tm.tmHeight + px(2);
    const int icon = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    const int margin = classic ? px(12) : px(16);
    const int titleH = std::max(icon, lineH);

    RECT close = balloonClose_;
    OffsetRect(&close, 0, dy);
    if (classic) {
        // The system icon is shared (one size); copy it from its resource at
        // the size for this DPI, so it stays sharp.
        HICON shared = static_cast<HICON>(LoadImageW(nullptr, IDI_INFORMATION, IMAGE_ICON, 0, 0, LR_SHARED));
        HICON info = shared ? static_cast<HICON>(CopyImage(shared, IMAGE_ICON, icon, icon, LR_COPYFROMRESOURCE))
                            : nullptr;
        if (HICON draw = info ? info : shared) {
            DrawIconEx(dc, margin, dy + margin + (titleH - icon) / 2, draw, icon, icon, 0, nullptr, DI_NORMAL);
        }
        if (info) {
            DestroyIcon(info);
        }
        DrawFrameControl(dc, &close, DFC_CAPTION, DFCS_CAPTIONCLOSE | DFCS_FLAT);
    } else {
        HFONT glyphs = IconFont(dpi, 16);
        HGDIOBJ prev = SelectObject(dc, glyphs);
        RECT ir = {margin, dy + margin, margin + icon, dy + margin + titleH};
        SetTextColor(dc, ToColorRef(p.accent));
        DrawTextW(dc, L"\uE946", 1, &ir, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);  // Info
        HFONT closeFont = IconFont(dpi, 10);
        SelectObject(dc, closeFont);
        SetTextColor(dc, ToColorRef(p.secondary));
        DrawTextW(dc, L"\uE711", 1, &close, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);  // Cancel
        SelectObject(dc, prev);
        DeleteObject(glyphs);
        DeleteObject(closeFont);
        SetTextColor(dc, text);
    }
    RECT r = {margin + icon + px(8), dy + margin, client.right - margin - icon, dy + margin + titleH};
    DrawTextW(dc, kBalloonTitle, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);

    SelectObject(dc, font);
    int y = dy + margin + titleH + px(8);
    r = {margin, y, client.right - margin, y + lineH};
    DrawTextW(dc, BalloonIntro(options_.prefixKey), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    y += lineH;
    int keyW = 0;
    for (const Item& it : page_) {
        keyW = std::max(keyW, TextWidth(dc, it.label));
    }
    for (const Item& it : page_) {
        r = {margin + px(16), y, margin + px(16) + keyW, y + lineH};
        DrawTextW(dc, it.label.c_str(), static_cast<int>(it.label.size()), &r,
                  DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        r = {r.right + px(16), y, client.right - margin, y + lineH};
        DrawTextW(dc, it.text.c_str(), static_cast<int>(it.text.size()), &r,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
        y += lineH;
    }

    RECT button = balloonButton_;
    OffsetRect(&button, 0, dy);
    if (!classic && !hc) {
        // Windows 11 secondary button: a slightly raised rounded rectangle.
        const bool dark = AppsUseDarkTheme();
        const D2D1_COLOR_F bg = p.background;
        SetDCBrushColor(dc, Blend(dark ? Rgb(0xFFFFFF, 0.06f) : Rgb(0xFFFFFF, 0.7f), bg));
        SetDCPenColor(dc, Blend(dark ? Rgb(0xFFFFFF, 0.09f) : Rgb(0x000000, 0.13f), bg));
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
        HGDIOBJ oldPen = SelectObject(dc, GetStockObject(DC_PEN));
        RoundRect(dc, button.left, button.top, button.right, button.bottom, px(8), px(8));
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        SetTextColor(dc, text);
    } else {
        HTHEME theme = hc ? nullptr : OpenThemeDataForDpi(balloonHwnd_, L"BUTTON", dpi);
        if (theme) {
            DrawThemeBackground(theme, dc, BP_PUSHBUTTON, PBS_NORMAL, &button, nullptr);
            CloseThemeData(theme);
        } else {
            DrawFrameControl(dc, &button, DFC_BUTTON, DFCS_BUTTONPUSH);
        }
        SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
    }
    DrawTextW(dc, kBalloonButton, -1, &button, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);

    BitBlt(hdc, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldFont);
    DeleteObject(font);
    DeleteObject(bold);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

void CandidateUI::OnClickBalloon(POINT pt) {
    if (!owner_) {
        return;
    }
    ComPtr<CandidateUI> keep(this);
    pt.y -= balloonTailTop_ ? balloonTailH_ : 0;
    if (Inside(balloonButton_, pt)) {
        balloonDismissed_ = true;
        HideBalloon();
        owner_->DisablePrefixHints();
    } else if (Inside(balloonClose_, pt)) {
        balloonDismissed_ = true;
        HideBalloon();
        UpdateReading();
    }
}

LRESULT CALLBACK CandidateUI::BalloonWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    auto* self = reinterpret_cast<CandidateUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        if (self) {
            self->RenderBalloon(ps.hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DPICHANGED:
        PostMessageW(hwnd, kRelayoutMessage, 0, 0);
        return 0;
    case kRelayoutMessage:
        if (self && IsWindowVisible(hwnd)) {
            self->UpdateBalloon();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONUP:
        if (self) {
            self->OnClickBalloon({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        }
        return 0;
    case WM_NCDESTROY:
        if (self) {
            self->balloonHwnd_ = nullptr;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// The reading box shows the radicals while the candidate list is closed.
// While it is open, the list's title shows them instead.
void CandidateUI::UpdateReading() {
    const bool listShown = (hwnd_ && IsWindowVisible(hwnd_)) || (balloonHwnd_ && IsWindowVisible(balloonHwnd_));
    // An application that draws the candidate list itself (a game) gets no
    // popups from us at all.
    const bool appDraws = elementBegun_ && !showOwnWindow_;
    if (!options_.traditionalLook || reading_.empty() || listShown || appDraws || !threadFocused_ || !owner_) {
        HideReading();
        return;
    }
    if (!readingHwnd_) {
        if (!g_readingClassRegistered.load()) {
            WNDCLASSEXW wc = {sizeof(wc)};
            wc.lpfnWndProc = ReadingWndProc;
            wc.hInstance = g_hInstance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kReadingClass;
            if (RegisterClassExW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
                g_readingClassRegistered = true;
            }
        }
        readingHwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kReadingClass, L"",
                                       WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, g_hInstance, this);
        if (!readingHwnd_) {
            return;
        }
        SetClassicFrame(readingHwnd_, true);
    }
    // Size for five radicals, so the box does not grow while typing.
    for (int pass = 0; pass < 2; ++pass) {
        const UINT dpi = GetDpiForWindow(readingHwnd_) ? GetDpiForWindow(readingHwnd_) : 96;
        HDC dc = GetDC(readingHwnd_);
        HGDIOBJ old = SelectObject(dc, ClassicFont(dpi));
        TEXTMETRICW tm = {};
        GetTextMetricsW(dc, &tm);
        const int textW = std::max(TextWidth(dc, std::wstring(Engine::kMaxCodeLetters, L'國')), TextWidth(dc, reading_));
        SelectObject(dc, old);
        ReleaseDC(readingHwnd_, dc);
        const int frame = MulDiv(2 + 4, static_cast<int>(dpi), 96);  // Edge and padding.
        const int w = textW + 2 * frame, h = tm.tmHeight + 2 * frame;
        const POINT pt = PopupPosition(haveAnchor_, anchor_, w, h);
        SetWindowPos(readingHwnd_, HWND_TOPMOST, pt.x, pt.y, w, h, SWP_NOACTIVATE);
        if (GetDpiForWindow(readingHwnd_) == dpi) {
            break;
        }
    }
    if (!IsWindowVisible(readingHwnd_)) {
        ShowWindow(readingHwnd_, SW_SHOWNOACTIVATE);
    }
    InvalidateRect(readingHwnd_, nullptr, FALSE);
    UpdateWindow(readingHwnd_);
}

void CandidateUI::HideReading() {
    if (readingHwnd_ && IsWindowVisible(readingHwnd_)) {
        ShowWindow(readingHwnd_, SW_HIDE);
    }
}

void CandidateUI::RenderReading(HDC hdc) {
    RECT client;
    GetClientRect(readingHwnd_, &client);
    const UINT dpi = GetDpiForWindow(readingHwnd_) ? GetDpiForWindow(readingHwnd_) : 96;
    Fill(hdc, client, GetSysColor(COLOR_BTNFACE));
    RECT r = client;
    DrawEdge(hdc, &r, EDGE_RAISED, BF_RECT);
    HGDIOBJ old = SelectObject(hdc, ClassicFont(dpi));
    SetBkMode(hdc, TRANSPARENT);
    // The radicals in their colour, or a code with no character in red.
    const bool plain = HighContrast() || !options_.useCodeColors;
    SetTextColor(hdc, plain            ? GetSysColor(COLOR_BTNTEXT)
                      : readingFailed_ ? static_cast<COLORREF>(options_.errorColor)
                                       : static_cast<COLORREF>(options_.codeColor));
    r.left += MulDiv(4, static_cast<int>(dpi), 96);
    DrawTextW(hdc, reading_.c_str(), static_cast<int>(reading_.size()), &r,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX);
    SelectObject(hdc, old);
}

LRESULT CALLBACK CandidateUI::ReadingWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    auto* self = reinterpret_cast<CandidateUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        if (self) {
            self->RenderReading(ps.hdc);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DPICHANGED:
        PostMessageW(hwnd, kRelayoutMessage, 0, 0);
        return 0;
    case kRelayoutMessage:
        if (self && IsWindowVisible(hwnd)) {
            self->UpdateReading();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_NCDESTROY:
        if (self) {
            self->readingHwnd_ = nullptr;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK CandidateUI::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    auto* self = reinterpret_cast<CandidateUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        if (self && self->options_.traditionalLook) {
            self->RenderClassic(ps.hdc);
        } else if (self) {
            self->Render();
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_LBUTTONUP:
        if (self && self->options_.traditionalLook) {
            self->OnClickClassic({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        } else if (self) {
            self->OnClick({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        }
        return 0;
    case WM_SIZE:
        if (self && self->target_) {
            self->target_->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        }
        return 0;
    case WM_DPICHANGED:
        PostMessageW(hwnd, kRelayoutMessage, 0, 0);
        return 0;
    case kRelayoutMessage:
        if (self && IsWindowVisible(hwnd)) {
            self->ShowWindowIfAllowed();
        }
        return 0;
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    case WM_NCDESTROY:
        if (self) {
            self->target_.Reset();
            self->hwnd_ = nullptr;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        break;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

}  // namespace nova
