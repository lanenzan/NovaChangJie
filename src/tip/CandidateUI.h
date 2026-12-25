// NovaChangJie text service - candidate list: a TSF UI element (so games and
// immersive apps can draw it themselves) plus our own Windows 11 style popup.
// 傳統模式 draws a classic gray list instead, and a small reading box that
// shows the radicals being typed.
#pragma once

#include "Globals.h"

#include <d2d1.h>
#include <dwrite.h>

#include <string>
#include <vector>

#include "Engine.h"

namespace nova {

class TextService;

class CandidateUI final : public ITfCandidateListUIElementBehavior {
public:
    explicit CandidateUI(TextService* owner);

    void SetOptions(const Options& options);
    // Shows, refreshes or hides the list to match the engine. `anchor` is the
    // composition rectangle in screen coordinates (nullptr keeps the old one).
    void Update(const Engine& engine, const RECT* anchor, ITfContext* context);
    void Move(const RECT& anchor);
    // 傳統模式: a code with no character, shown in red in the reading box.
    void SetFailedReading(const std::u16string& code) { failedReading_.assign(code.begin(), code.end()); }
    void SetThreadFocus(bool focused);
    bool IsVisible() const { return elementBegun_; }
    void Destroy();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfUIElement
    STDMETHODIMP GetDescription(BSTR* pbstrDescription) override;
    STDMETHODIMP GetGUID(GUID* pguid) override;
    STDMETHODIMP Show(BOOL bShow) override;
    STDMETHODIMP IsShown(BOOL* pbShow) override;

    // ITfCandidateListUIElement
    STDMETHODIMP GetUpdatedFlags(DWORD* pdwFlags) override;
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr** ppdim) override;
    STDMETHODIMP GetCount(UINT* puCount) override;
    STDMETHODIMP GetSelection(UINT* puIndex) override;
    STDMETHODIMP GetString(UINT uIndex, BSTR* pstr) override;
    STDMETHODIMP GetPageIndex(UINT* pIndex, UINT uSize, UINT* puPageCnt) override;
    STDMETHODIMP SetPageIndex(UINT* pIndex, UINT uPageCnt) override;
    STDMETHODIMP GetCurrentPage(UINT* puPage) override;

    // ITfCandidateListUIElementBehavior
    STDMETHODIMP SetSelection(UINT nIndex) override;
    STDMETHODIMP Finalize() override;
    STDMETHODIMP Abort() override;

private:
    ~CandidateUI();

    struct Item {
        std::wstring label;
        std::wstring text;
        std::wstring hint;
        float labelWidth = 0, textWidth = 0, hintWidth = 0;
        D2D1_RECT_F rect = {};  // Item rectangle in DIPs (for hit testing).
    };
    struct Palette {
        D2D1_COLOR_F background, border, text, selectedText, secondary, hint, selection, accent;
    };

    // 傳統模式 (classic look), drawn with GDI in device pixels.
    void LayoutClassic();
    void RenderClassic(HDC hdc);
    void OnClickClassic(POINT pt);
    HFONT ClassicFont(UINT dpi);
    // 傳統模式: balloon tip listing what can follow the ` key.
    void UpdateBalloon();
    void HideBalloon();
    void LayoutBalloon(HDC dc, UINT dpi, SIZE* size);
    void RenderBalloon(HDC hdc);
    void OnClickBalloon(POINT pt);
    static LRESULT CALLBACK BalloonWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void UpdateReading();
    void HideReading();
    void RenderReading(HDC hdc);
    static LRESULT CALLBACK ReadingWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void EndElement();
    void ShowWindowIfAllowed();
    void HideWindow();
    bool EnsureWindow();
    bool EnsureDeviceResources();
    void DiscardDeviceResources();
    bool EnsureTextFormats();
    void LayoutItems();
    void PositionWindow();
    void Render();
    void OnClick(POINT pt);
    Palette CurrentPalette() const;
    float Scale() const;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    std::atomic<ULONG> refs_{1};
    TextService* owner_ = nullptr;
    Options options_;

    // Snapshot of the engine's list.
    std::vector<std::wstring> all_;  // Every candidate, for UI element clients.
    std::vector<Item> page_;
    size_t selection_ = 0;
    size_t pageStart_ = 0;
    size_t pageSize_ = 9;
    size_t pageCount_ = 0;
    ComPtr<ITfDocumentMgr> documentMgr_;

    // UI element state.
    DWORD elementId_ = static_cast<DWORD>(-1);
    bool elementBegun_ = false;
    bool showOwnWindow_ = true;
    bool threadFocused_ = true;

    // Window and rendering.
    HWND hwnd_ = nullptr;
    RECT anchor_ = {};
    bool haveAnchor_ = false;
    D2D1_SIZE_F size_ = {};  // Content size in DIPs.
    D2D1_RECT_F prevRect_ = {}, nextRect_ = {};
    ComPtr<ID2D1Factory> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID2D1HwndRenderTarget> target_;
    ComPtr<IDWriteTextFormat> textFormat_, labelFormat_, hintFormat_;
    float formatFontSize_ = 0;
    bool dwmRounded_ = false;

    // 傳統模式.
    std::wstring reading_;   // Radicals being typed (shown in the box, or as the list title).
    std::wstring failedReading_;
    bool readingFailed_ = false;  // reading_ is a code with no character (drawn in red).
    HWND readingHwnd_ = nullptr;
    HFONT classicFont_ = nullptr;
    UINT classicFontDpi_ = 0;
    UINT classicFontSize_ = 0;
    std::vector<RECT> classicRows_;
    RECT classicTitle_ = {}, classicList_ = {}, classicUp_ = {}, classicDown_ = {}, classicTrack_ = {},
         classicThumb_ = {}, classicMore_ = {};
    int classicLabelWidth_ = 0, classicTextWidth_ = 0, classicPad_ = 0;

    // Balloon for the ` key (傳統模式).
    bool prefixMenu_ = false;        // The engine has only ` so far.
    bool balloonDismissed_ = false;  // Closed with X until the prefix ends.
    HWND balloonHwnd_ = nullptr;
    bool balloonTailTop_ = true;     // The tail points up to the caret (else down).
    int balloonTailX_ = 0;           // Tail tip, from the window's left edge.
    int balloonTailH_ = 0;
    RECT balloonClose_ = {}, balloonButton_ = {};
};

// Called from DllMain on unload.
void UnregisterCandidateWindowClass();

}  // namespace nova
