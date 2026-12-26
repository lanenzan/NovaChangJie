#include "DisplayAttribute.h"

#include <oleauto.h>

#include <algorithm>

namespace nova {

namespace {

// Dotted underline in the text colour, like the inbox Chinese IMEs.
const TF_DISPLAYATTRIBUTE kInputAttribute = {
    {TF_CT_NONE, 0},  // crText
    {TF_CT_NONE, 0},  // crBk
    TF_LS_DOT,        // lsStyle
    FALSE,            // fBoldLine
    {TF_CT_NONE, 0},  // crLine
    TF_ATTR_INPUT,    // bAttr
};

// 傳統模式: the code being typed is a highlighted block in the selection colours.
const TF_DISPLAYATTRIBUTE kTargetAttribute = {
    {TF_CT_SYSCOLOR, {COLOR_HIGHLIGHTTEXT}},  // crText
    {TF_CT_SYSCOLOR, {COLOR_HIGHLIGHT}},      // crBk
    TF_LS_NONE,                              // lsStyle
    FALSE,                                   // fBoldLine
    {TF_CT_NONE, 0},                         // crLine
    TF_ATTR_TARGET_CONVERTED,                // bAttr
};

std::atomic<COLORREF> g_errorColor{RGB(0xE0, 0x00, 0x00)};
std::atomic<COLORREF> g_codeColor{RGB(0x00, 0x80, 0x00)};
std::atomic<bool> g_useCodeColors{true};

// A code with no character: red (or the colour set), until the next key.
const TF_DISPLAYATTRIBUTE kErrorAttribute = {
    {TF_CT_COLORREF, {RGB(0xE0, 0x00, 0x00)}},  // crText
    {TF_CT_NONE, 0},                           // crBk
    TF_LS_DOT,                                 // lsStyle
    FALSE,                                     // fBoldLine
    {TF_CT_COLORREF, {RGB(0xE0, 0x00, 0x00)}},  // crLine
    TF_ATTR_INPUT_ERROR,                       // bAttr
};

// The radicals being typed: dotted underline in their colour (green by default).
const TF_DISPLAYATTRIBUTE kCodeAttribute = {
    {TF_CT_COLORREF, {RGB(0x00, 0x80, 0x00)}},  // crText
    {TF_CT_NONE, 0},                           // crBk
    TF_LS_DOT,                                 // lsStyle
    FALSE,                                     // fBoldLine
    {TF_CT_COLORREF, {RGB(0x00, 0x80, 0x00)}},  // crLine
    TF_ATTR_INPUT,                             // bAttr
};

const GUID* const kGuids[] = {&GUID_NovaDisplayAttributeInput, &GUID_NovaDisplayAttributeTarget,
                              &GUID_NovaDisplayAttributeError, &GUID_NovaDisplayAttributeCode};
const TF_DISPLAYATTRIBUTE* const kAttributes[] = {&kInputAttribute, &kTargetAttribute, &kErrorAttribute,
                                                  &kCodeAttribute};
const wchar_t* const kDescriptions[] = {L"NovaChangJie Input", L"NovaChangJie Target", L"NovaChangJie Error",
                                        L"NovaChangJie Code"};

}  // namespace

bool SetErrorColor(COLORREF color) { return g_errorColor.exchange(color) != color; }
bool SetCodeColor(COLORREF color) { return g_codeColor.exchange(color) != color; }
bool SetUseCodeColors(bool use) { return g_useCodeColors.exchange(use) != use; }

DisplayAttributeInfo::DisplayAttributeInfo(ULONG kind) : kind_(kind < kCount ? kind : 0) { DllAddRef(); }

ULONG DisplayAttributeInfo::KindOf(REFGUID guid) {
    for (ULONG i = 0; i < kCount; ++i) {
        if (IsEqualGUID(guid, *kGuids[i])) {
            return i;
        }
    }
    return kCount;
}
DisplayAttributeInfo::~DisplayAttributeInfo() { DllRelease(); }

STDMETHODIMP DisplayAttributeInfo::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) {
        return E_INVALIDARG;
    }
    if (riid == IID_IUnknown || riid == IID_ITfDisplayAttributeInfo) {
        *ppv = static_cast<ITfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) DisplayAttributeInfo::AddRef() { return ++refs_; }

STDMETHODIMP_(ULONG) DisplayAttributeInfo::Release() {
    ULONG r = --refs_;
    if (r == 0) {
        delete this;
    }
    return r;
}

STDMETHODIMP DisplayAttributeInfo::GetGUID(GUID* pguid) {
    if (!pguid) {
        return E_INVALIDARG;
    }
    *pguid = *kGuids[kind_];
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::GetDescription(BSTR* pbstrDesc) {
    if (!pbstrDesc) {
        return E_INVALIDARG;
    }
    *pbstrDesc = SysAllocString(kDescriptions[kind_]);
    return *pbstrDesc ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP DisplayAttributeInfo::GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda) {
    if (!pda) {
        return E_INVALIDARG;
    }
    *pda = *kAttributes[kind_];
    if ((kind_ == 2 || kind_ == 3) && !g_useCodeColors.load()) {
        pda->crText = kInputAttribute.crText;
        pda->crLine = kInputAttribute.crLine;
        return S_OK;
    }
    if (kind_ == 2) {
        pda->crText.cr = pda->crLine.cr = g_errorColor.load();
    }
    if (kind_ == 3) {
        pda->crText.cr = pda->crLine.cr = g_codeColor.load();
    }
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::SetAttributeInfo(const TF_DISPLAYATTRIBUTE*) { return E_NOTIMPL; }
STDMETHODIMP DisplayAttributeInfo::Reset() { return S_OK; }

EnumDisplayAttributeInfo::EnumDisplayAttributeInfo() { DllAddRef(); }
EnumDisplayAttributeInfo::~EnumDisplayAttributeInfo() { DllRelease(); }

STDMETHODIMP EnumDisplayAttributeInfo::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) {
        return E_INVALIDARG;
    }
    if (riid == IID_IUnknown || riid == IID_IEnumTfDisplayAttributeInfo) {
        *ppv = static_cast<IEnumTfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) EnumDisplayAttributeInfo::AddRef() { return ++refs_; }

STDMETHODIMP_(ULONG) EnumDisplayAttributeInfo::Release() {
    ULONG r = --refs_;
    if (r == 0) {
        delete this;
    }
    return r;
}

STDMETHODIMP EnumDisplayAttributeInfo::Clone(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (!ppEnum) {
        return E_INVALIDARG;
    }
    auto* clone = new (std::nothrow) EnumDisplayAttributeInfo();
    if (!clone) {
        return E_OUTOFMEMORY;
    }
    clone->index_ = index_;
    *ppEnum = clone;
    return S_OK;
}

STDMETHODIMP EnumDisplayAttributeInfo::Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo, ULONG* pcFetched) {
    if (!rgInfo) {
        return E_INVALIDARG;
    }
    ULONG fetched = 0;
    while (fetched < ulCount && index_ < DisplayAttributeInfo::kCount) {
        auto* info = new (std::nothrow) DisplayAttributeInfo(index_);
        if (!info) {
            break;
        }
        rgInfo[fetched++] = info;
        ++index_;
    }
    if (pcFetched) {
        *pcFetched = fetched;
    }
    return fetched == ulCount ? S_OK : S_FALSE;
}

STDMETHODIMP EnumDisplayAttributeInfo::Reset() {
    index_ = 0;
    return S_OK;
}

STDMETHODIMP EnumDisplayAttributeInfo::Skip(ULONG ulCount) {
    const ULONG left = DisplayAttributeInfo::kCount - std::min(index_, DisplayAttributeInfo::kCount);
    const ULONG skipped = std::min(ulCount, left);
    index_ += skipped;
    return skipped == ulCount ? S_OK : S_FALSE;
}

}  // namespace nova
