// NovaChangJie text service - display attributes: the composition underline,
// the highlighted block of 傳統模式, and red for a code with no character.
#pragma once

#include "Globals.h"

namespace nova {

// The colour of a code with no character (from Options::errorColor). Returns
// whether it changed, so applications can be told to redraw.
bool SetErrorColor(COLORREF color);
// The colour of the radicals being typed (Options::codeColor).
bool SetCodeColor(COLORREF color);
// Whether the two colours are used (Options::useCodeColors). When off, both
// look like the rest of the composition.
bool SetUseCodeColors(bool use);

class DisplayAttributeInfo final : public ITfDisplayAttributeInfo {
public:
    // 0: input (dotted underline), 1: target (highlighted), 2: error (red),
    // 3: code (the radicals being typed, in their colour).
    explicit DisplayAttributeInfo(ULONG kind = 0);
    static constexpr ULONG kCount = 4;
    // The attribute with this GUID, or kCount if it is not ours.
    static ULONG KindOf(REFGUID guid);

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP GetGUID(GUID* pguid) override;
    STDMETHODIMP GetDescription(BSTR* pbstrDesc) override;
    STDMETHODIMP GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda) override;
    STDMETHODIMP SetAttributeInfo(const TF_DISPLAYATTRIBUTE* pda) override;
    STDMETHODIMP Reset() override;

private:
    ~DisplayAttributeInfo();
    std::atomic<ULONG> refs_{1};
    ULONG kind_ = 0;
};

class EnumDisplayAttributeInfo final : public IEnumTfDisplayAttributeInfo {
public:
    EnumDisplayAttributeInfo();

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP Clone(IEnumTfDisplayAttributeInfo** ppEnum) override;
    STDMETHODIMP Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo, ULONG* pcFetched) override;
    STDMETHODIMP Reset() override;
    STDMETHODIMP Skip(ULONG ulCount) override;

private:
    ~EnumDisplayAttributeInfo();
    std::atomic<ULONG> refs_{1};
    ULONG index_ = 0;
};

}  // namespace nova
