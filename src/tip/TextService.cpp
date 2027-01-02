#include "TextService.h"

#include <InputScope.h>
#include <oleauto.h>
#include <shellapi.h>

#include <algorithm>
#include <ctime>
#include <string_view>
#include <vector>

#include "CandidateUI.h"
#include "DisplayAttribute.h"
#include "EditSession.h"
#include "LangBarButton.h"
#include "SettingsStore.h"
#include "SharedData.h"
#include "Unicode.h"

namespace nova {

namespace {

int64_t Now() { return static_cast<int64_t>(_time64(nullptr)); }

const wchar_t* AsWide(const std::u16string& s) { return reinterpret_cast<const wchar_t*>(s.c_str()); }

constexpr TF_PRESERVEDKEY kFullShapeKey = {VK_SPACE, TF_MOD_SHIFT};
constexpr ULONGLONG kTapMaxMs = 800;

// GUID_PROP_INPUTSCOPE (InputScope.h), defined here so no extra library is needed.
constexpr GUID kPropInputScope = {0x1713dd5a, 0x68e7, 0x4a5b, {0x9a, 0xf6, 0x59, 0x2a, 0x59, 0x5c, 0x77, 0x8d}};

bool IsDown(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

// Whether a mouse button is down or was pressed since the last call. Clicks
// do not reach the key event sink.
bool MouseButtonUsed() {
    bool used = false;
    for (int vk : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
        used = GetAsyncKeyState(vk) != 0 || used;  // Ask for every button: this resets its "was pressed" bit.
    }
    return used;
}

// <install dir>\lm\NovaChangJieLM.exe; this DLL is in <install dir>\<arch>.
std::wstring HelperPath() {
    wchar_t path[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(g_hInstance, path, ARRAYSIZE(path));
    if (n == 0 || n >= ARRAYSIZE(path)) {
        return {};
    }
    std::wstring dir(path, n);
    for (int up = 0; up < 2; ++up) {
        size_t slash = dir.find_last_of(L'\\');
        if (slash == std::wstring::npos) {
            return {};
        }
        dir.resize(slash);
    }
    return dir + L"\\lm\\NovaChangJieLM.exe";
}

// Big5 code -> Unicode with Windows' code page 950 (for `B in the engine).
char32_t DecodeBig5(uint16_t big5) {
    const char bytes[2] = {static_cast<char>(big5 >> 8), static_cast<char>(big5 & 0xFF)};
    if (static_cast<unsigned char>(bytes[0]) < 0x81) {
        return 0;  // Double-byte codes only.
    }
    wchar_t wide[2] = {};
    int n = MultiByteToWideChar(950, MB_ERR_INVALID_CHARS, bytes, 2, wide, 2);
    return n == 1 ? static_cast<char32_t>(wide[0]) : 0;
}

}  // namespace

HRESULT TextService::CreateInstance(IUnknown* outer, REFIID riid, void** ppv) {
    if (!ppv) {
        return E_INVALIDARG;
    }
    *ppv = nullptr;
    if (outer) {
        return CLASS_E_NOAGGREGATION;
    }
    auto* service = new (std::nothrow) TextService();
    if (!service) {
        return E_OUTOFMEMORY;
    }
    HRESULT hr = service->QueryInterface(riid, ppv);
    service->Release();
    return hr;
}

TextService::TextService() { DllAddRef(); }
TextService::~TextService() { DllRelease(); }

STDMETHODIMP TextService::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) {
        return E_INVALIDARG;
    }
    *ppv = nullptr;
    if (riid == IID_IUnknown || riid == IID_ITfTextInputProcessor || riid == IID_ITfTextInputProcessorEx) {
        *ppv = static_cast<ITfTextInputProcessorEx*>(this);
    } else if (riid == IID_ITfThreadMgrEventSink) {
        *ppv = static_cast<ITfThreadMgrEventSink*>(this);
    } else if (riid == IID_ITfThreadFocusSink) {
        *ppv = static_cast<ITfThreadFocusSink*>(this);
    } else if (riid == IID_ITfKeyEventSink) {
        *ppv = static_cast<ITfKeyEventSink*>(this);
    } else if (riid == IID_ITfCompositionSink) {
        *ppv = static_cast<ITfCompositionSink*>(this);
    } else if (riid == IID_ITfDisplayAttributeProvider) {
        *ppv = static_cast<ITfDisplayAttributeProvider*>(this);
    } else if (riid == IID_ITfCompartmentEventSink) {
        *ppv = static_cast<ITfCompartmentEventSink*>(this);
    } else if (riid == IID_ITfTextLayoutSink) {
        *ppv = static_cast<ITfTextLayoutSink*>(this);
    } else if (riid == IID_ITfFunctionProvider) {
        *ppv = static_cast<ITfFunctionProvider*>(this);
    } else if (riid == IID_ITfFunction || riid == IID_ITfFnConfigure) {
        *ppv = static_cast<ITfFnConfigure*>(this);
    } else if (riid == IID_ITfInputProcessorProfileActivationSink) {
        *ppv = static_cast<ITfInputProcessorProfileActivationSink*>(this);
    }
    if (!*ppv) {
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG) TextService::AddRef() { return ++refs_; }

STDMETHODIMP_(ULONG) TextService::Release() {
    ULONG r = --refs_;
    if (r == 0) {
        delete this;
    }
    return r;
}

// ---------------------------------------------------------------------------
// Activation

STDMETHODIMP TextService::Activate(ITfThreadMgr* ptim, TfClientId tid) { return ActivateEx(ptim, tid, 0); }

STDMETHODIMP TextService::ActivateEx(ITfThreadMgr* ptim, TfClientId tid, DWORD dwFlags) {
    if (!ptim) {
        return E_INVALIDARG;
    }
    threadMgr_ = ptim;
    clientId_ = tid;
    activateFlags_ = dwFlags;

    // Which of our profiles (倉頡 / 速成) is being activated.
    ComPtr<ITfInputProcessorProfileMgr> profiles;
    TF_INPUTPROCESSORPROFILE active = {};
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&profiles))) &&
        SUCCEEDED(profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &active)) &&
        IsEqualCLSID(active.clsid, CLSID_NovaTextService)) {
        quick_ = IsEqualGUID(active.guidProfile, GUID_NovaQuickProfile);
    }

    ReloadOptionsIfChanged(true);
    SharedData& shared = SharedData::Get();
    engine_.SetDictionary(shared.Dict());
    // The logon screen is not the user's own session: no learned words or user
    // words there, and no text to the helper.
    engine_.SetUserModel(IsSecureMode() ? nullptr : &shared.User());
    engine_.SetBig5Decoder(DecodeBig5);
    engine_.SetSentenceScorer(IsSecureMode() ? nullptr : &lm_);
    lm_.SetHelperPath(HelperPath());
    engine_.SetOptions(options_);
    engine_.SetChinese(options_.startInChinese);
    engine_.SetFullShape(options_.startFullShape);
    engine_.SetChinesePunct(options_.chinesePunctuation);

    ComPtr<ITfSource> source;
    if (FAILED(threadMgr_.As(&source)) ||
        FAILED(source->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this),
                                  &threadMgrSinkCookie_)) ||
        FAILED(source->AdviseSink(IID_ITfThreadFocusSink, static_cast<ITfThreadFocusSink*>(this),
                                  &threadFocusSinkCookie_))) {
        Deactivate();
        return E_FAIL;
    }
    source->AdviseSink(IID_ITfInputProcessorProfileActivationSink,
                       static_cast<ITfInputProcessorProfileActivationSink*>(this), &profileSinkCookie_);

    ComPtr<ITfKeystrokeMgr> keystrokes;
    if (FAILED(threadMgr_.As(&keystrokes)) ||
        FAILED(keystrokes->AdviseKeyEventSink(clientId_, static_cast<ITfKeyEventSink*>(this), TRUE))) {
        Deactivate();
        return E_FAIL;
    }
    keySinkAdvised_ = true;
    static const wchar_t kFullDesc[] = L"Full / half shape";
    keystrokes->PreserveKey(clientId_, GUID_NovaPreservedKeyFullShape, &kFullShapeKey, kFullDesc,
                            ARRAYSIZE(kFullDesc) - 1);

    ComPtr<ITfCategoryMgr> categories;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&categories)))) {
        categories->RegisterGUID(GUID_NovaDisplayAttributeInput, &inputAttributeAtom_);
        categories->RegisterGUID(GUID_NovaDisplayAttributeTarget, &targetAttributeAtom_);
        categories->RegisterGUID(GUID_NovaDisplayAttributeError, &errorAttributeAtom_);
        categories->RegisterGUID(GUID_NovaDisplayAttributeCode, &codeAttributeAtom_);
    }

    ComPtr<ITfSourceSingle> single;
    if (SUCCEEDED(threadMgr_.As(&single)) &&
        SUCCEEDED(single->AdviseSingleSink(clientId_, IID_ITfFunctionProvider,
                                           static_cast<ITfFunctionProvider*>(this)))) {
        functionProviderAdvised_ = true;
    }

    candidateUI_.Attach(new (std::nothrow) CandidateUI(this));
    if (candidateUI_) {
        candidateUI_->SetOptions(options_);
    }

    langBarButton_.Attach(new (std::nothrow) LangBarButton(this));
    ComPtr<ITfLangBarItemMgr> langBar;
    if (langBarButton_ && SUCCEEDED(threadMgr_.As(&langBar))) {
        langBar->AddItem(langBarButton_.Get());
    }

    InitCompartments();
    ComPtr<ITfDocumentMgr> focus;
    modeSettled_ = SUCCEEDED(threadMgr_->GetFocus(&focus)) && focus;
    return S_OK;
}

STDMETHODIMP TextService::Deactivate() {
    FinishComposition();

    if (candidateUI_) {
        candidateUI_->Destroy();
        candidateUI_.Reset();
    }
    if (langBarButton_) {
        ComPtr<ITfLangBarItemMgr> langBar;
        if (threadMgr_ && SUCCEEDED(threadMgr_.As(&langBar))) {
            langBar->RemoveItem(langBarButton_.Get());
        }
        langBarButton_->Detach();
        langBarButton_.Reset();
    }
    UninitCompartments();

    if (threadMgr_) {
        ComPtr<ITfSourceSingle> single;
        if (functionProviderAdvised_ && SUCCEEDED(threadMgr_.As(&single))) {
            single->UnadviseSingleSink(clientId_, IID_ITfFunctionProvider);
        }
        functionProviderAdvised_ = false;

        ComPtr<ITfKeystrokeMgr> keystrokes;
        if (SUCCEEDED(threadMgr_.As(&keystrokes))) {
            keystrokes->UnpreserveKey(GUID_NovaPreservedKeyFullShape, &kFullShapeKey);
            if (keySinkAdvised_) {
                keystrokes->UnadviseKeyEventSink(clientId_);
            }
        }
        keySinkAdvised_ = false;

        ComPtr<ITfSource> source;
        if (SUCCEEDED(threadMgr_.As(&source))) {
            if (threadMgrSinkCookie_ != TF_INVALID_COOKIE) {
                source->UnadviseSink(threadMgrSinkCookie_);
            }
            if (threadFocusSinkCookie_ != TF_INVALID_COOKIE) {
                source->UnadviseSink(threadFocusSinkCookie_);
            }
            if (profileSinkCookie_ != TF_INVALID_COOKIE) {
                source->UnadviseSink(profileSinkCookie_);
            }
        }
    }
    threadMgrSinkCookie_ = threadFocusSinkCookie_ = profileSinkCookie_ = TF_INVALID_COOKIE;

    SaveUserData(true);
    threadMgr_.Reset();
    clientId_ = TF_CLIENTID_NULL;
    return S_OK;
}

// ---------------------------------------------------------------------------
// Focus

STDMETHODIMP TextService::OnSetFocus(ITfDocumentMgr* focus, ITfDocumentMgr* previous) {
    RememberWindow(focus ? focus : previous);
    FinishComposition();  // Before new settings can change the conversion.
    ReloadOptionsIfChanged(false);
    SharedData::Get().RefreshUserPhrases();
    UpdateCandidateWindow(nullptr);
    if (focus && !modeSettled_) {
        modeSettled_ = true;
        ModeChanged();
    }
    if (!focus) {
        SaveUserData(false);
    }
    return S_OK;
}

STDMETHODIMP TextService::OnSetThreadFocus() {
    if (candidateUI_) {
        candidateUI_->SetThreadFocus(true);
    }
    return S_OK;
}

STDMETHODIMP TextService::OnKillThreadFocus() {
    if (candidateUI_) {
        candidateUI_->SetThreadFocus(false);
    }
    return S_OK;
}

STDMETHODIMP TextService::OnSetFocus(BOOL fForeground) {
    if (fForeground) {
        ReloadOptionsIfChanged(false);
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// Keys

bool TextService::ShouldHandle(WPARAM vk) const {
    switch (vk) {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
    case VK_APPS:
    case VK_CAPITAL:
    case VK_NUMLOCK:
    case VK_SCROLL:
    case VK_PAUSE:
    case VK_SNAPSHOT:
    case VK_INSERT:
    case VK_PROCESSKEY:
    case VK_PACKET:
        return false;
    default:
        break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return false;
    }
    if (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2) {
        return false;  // Media keys.
    }
    return true;
}

KeyInput TextService::TranslateKey(WPARAM vk, LPARAM lParam) const {
    KeyInput k;
    k.shift = IsDown(VK_SHIFT);
    k.ctrl = IsDown(VK_CONTROL);
    k.alt = IsDown(VK_MENU);
    k.capsLock = (GetKeyState(VK_CAPITAL) & 1) != 0;

    switch (vk) {
    case VK_SPACE:
        k.key = Key::Space;
        return k;
    case VK_RETURN:
        k.key = Key::Enter;
        return k;
    case VK_ESCAPE:
        k.key = Key::Escape;
        return k;
    case VK_BACK:
        k.key = Key::Backspace;
        return k;
    case VK_TAB:
        k.key = Key::Tab;
        return k;
    case VK_UP:
        k.key = Key::Up;
        return k;
    case VK_DOWN:
        k.key = Key::Down;
        return k;
    case VK_LEFT:
        k.key = Key::Left;
        return k;
    case VK_RIGHT:
        k.key = Key::Right;
        return k;
    case VK_PRIOR:
        k.key = Key::PageUp;
        return k;
    case VK_NEXT:
        k.key = Key::PageDown;
        return k;
    case VK_HOME:
        k.key = Key::Home;
        return k;
    case VK_END:
        k.key = Key::End;
        return k;
    case VK_DELETE:
        k.key = Key::Delete;
        return k;
    default:
        break;
    }

    if (vk >= 'A' && vk <= 'Z') {
        k.key = Key::Char;
        k.letter = static_cast<char>('a' + (vk - 'A'));
        bool upper = k.shift != k.capsLock;
        k.ch = static_cast<char32_t>(upper ? vk : 'a' + (vk - 'A'));
        return k;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        k.key = Key::Char;
        k.digit = static_cast<int>(vk - VK_NUMPAD0);
        k.ch = static_cast<char32_t>('0' + k.digit);
        k.shift = false;  // Shift+numpad digit is a navigation key, not a symbol.
        return k;
    }
    if (vk >= '0' && vk <= '9') {
        k.digit = static_cast<int>(vk - '0');
    }

    BYTE state[256];
    if (GetKeyboardState(state)) {
        state[VK_CONTROL] = state[VK_LCONTROL] = state[VK_RCONTROL] = 0;
        wchar_t buf[4] = {};
        UINT scan = (lParam >> 16) & 0xFF;
        // Flag 0x4: do not change the keyboard (dead key) state.
        int n = ToUnicodeEx(static_cast<UINT>(vk), scan, state, buf, ARRAYSIZE(buf), 0x4, GetKeyboardLayout(0));
        if (n == 1 && buf[0] >= 0x20) {
            k.key = Key::Char;
            k.ch = buf[0];
            return k;
        }
    }
    if (k.digit >= 0) {
        k.key = Key::Char;
        k.ch = static_cast<char32_t>('0' + k.digit);
    }
    return k;
}

// Keys that only remove a code with no character (shown in red). The
// application must not see them (Backspace would erase the text before the
// code), and the sentence before the code stays as it is.
static bool DismissesFailedCode(const KeyInput& key) {
    if (key.ctrl || key.alt) {
        return false;
    }
    switch (key.key) {
    case Key::Space:
    case Key::Escape:
    case Key::Backspace:
    case Key::Delete:
        return true;
    default:
        return false;
    }
}

// Keys that do nothing while a code with no character is shown.
static bool IgnoredByFailedCode(const KeyInput& key) {
    if (key.ctrl || key.alt) {
        return false;
    }
    switch (key.key) {
    case Key::Enter:
    case Key::Left:
    case Key::Right:
    case Key::Up:
    case Key::Down:
        return true;
    default:
        return false;
    }
}

// Which of the two Shift or Ctrl keys a key message is about.
static UINT SideOf(WPARAM vk, LPARAM lParam) {
    if (vk == VK_CONTROL) {
        return (lParam & 0x01000000) != 0 ? VK_RCONTROL : VK_LCONTROL;  // The right one is an extended key.
    }
    const UINT scan = (lParam >> 16) & 0xFF;
    return MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? VK_RSHIFT : VK_LSHIFT;
}

HRESULT TextService::HandleKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, bool test, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    if (wParam == VK_SHIFT || wParam == VK_CONTROL) {
        bool alone = !IsDown(wParam == VK_SHIFT ? VK_CONTROL : VK_SHIFT) && !IsDown(VK_MENU) && !IsDown(VK_LWIN) &&
                     !IsDown(VK_RWIN);
        bool repeat = (lParam & 0x40000000) != 0;
        if (!repeat) {
            MouseButtonUsed();  // Forget earlier clicks.
            tapKey_ = alone ? SideOf(wParam, lParam) : 0;
            tapDownTick_ = GetTickCount64();
        }
        return S_OK;
    }
    tapKey_ = 0;
    const bool finishKey = wParam == kFinishKey;
    if (finishKey || LOWORD(wParam) == VK_PACKET) {
        // Text from another program (VK_PACKET), such as a character picked in
        // 輸入法整合器. The application inserts it at the caret, so finish the
        // sentence first: the next key would otherwise replace the character
        // along with it. IMM32 applications get the finished sentence only after
        // the current key, so 輸入法整合器 sends kFinishKey before its text. The
        // application may skip OnKeyDown, so this is done in the test already.
        if (composition_ || engine_.IsComposing() || engine_.IsAssociation() || !failedReading_.empty()) {
            FinishComposition();
            UpdateCandidateWindow(nullptr);
        }
        *pfEaten = finishKey ? TRUE : FALSE;
        return S_OK;
    }
    if (!pic || !ShouldHandle(wParam) || !SharedData::Get().Dict()) {
        return S_OK;
    }

    // Respect read-only / disabled contexts (e.g. password boxes ask for this).
    ComPtr<ITfCompartmentMgr> ctxCompartments;
    if (SUCCEEDED(pic->QueryInterface(IID_PPV_ARGS(&ctxCompartments)))) {
        for (const GUID* g : {&GUID_COMPARTMENT_KEYBOARD_DISABLED, &GUID_COMPARTMENT_EMPTYCONTEXT}) {
            ComPtr<ITfCompartment> c;
            VARIANT v;
            VariantInit(&v);
            if (SUCCEEDED(ctxCompartments->GetCompartment(*g, &c)) && SUCCEEDED(c->GetValue(&v)) &&
                v.vt == VT_I4 && v.lVal != 0) {
                return S_OK;
            }
        }
    }

    // Password and PIN fields get no Chinese input: keys go straight to the
    // application, as in English mode. Private fields (InPrivate / incognito
    // windows) are typed in as usual but nothing is learned from them.
    if (!engine_.IsComposing()) {
        FieldKind field = ReadFieldKind(pic);
        engine_.SetPrivate(field != FieldKind::Normal);
        if (field == FieldKind::Password) {
            return S_OK;
        }
    }

    KeyInput key = TranslateKey(wParam, lParam);
    if (!failedReading_.empty()) {
        // A code with no character stays in red until the next key.
        // A key the engine uses (e.g. a radical) also starts the next code.
        // Keys that erase only clear it. Any other key (Ctrl+V, a digit with no
        // sentence before the code) clears it and goes on to the application; such a key
        // never reaches OnKeyDown, so that is done in the test already.
        if (IgnoredByFailedCode(key)) {
            *pfEaten = TRUE;
            return S_OK;
        }
        const bool dismisses = DismissesFailedCode(key);
        const bool used = !dismisses && engine_.WouldConsume(key);
        if (test && (used || dismisses)) {
            *pfEaten = TRUE;
            return S_OK;
        }
        failedReading_.clear();
        if (!used) {
            *pfEaten = dismisses ? TRUE : FALSE;
            ApplyOutput(pic, EngineOutput{});
            return S_OK;
        }
    }
    if (test) {
        *pfEaten = engine_.WouldConsume(key) ? TRUE : FALSE;
        // A key the IME passes through (e.g. Enter for a new line) never
        // reaches OnKeyDown, so dismiss the association list here.
        if (!*pfEaten && engine_.IsAssociation()) {
            engine_.Reset();
            UpdateCandidateWindow(nullptr);
        }
        return S_OK;
    }
    const bool hadCandidates = engine_.HasCandidates();
    EngineOutput out = engine_.Process(key, Now());
    *pfEaten = out.consumed ? TRUE : FALSE;
    if (out.beep) {
        if (options_.beep) {
            MessageBeep(MB_OK);
        }
        failedReading_ = out.failed;
    }
    if (out.consumed) {
        ApplyOutput(pic, out);
        if (!out.commit.empty()) {
            SaveUserData(false);
        }
    } else if (hadCandidates && !engine_.HasCandidates()) {
        UpdateCandidateWindow(nullptr);  // Association list was dismissed.
    }
    if (out.modeChanged) {
        ModeChanged();
    }
    return S_OK;
}

TextService::FieldKind TextService::ReadFieldKind(ITfContext* pic) {
    FieldKind kind = FieldKind::Normal;
    const HRESULT hr = EditSession::RequestSync(pic, clientId_, TF_ES_READ, [&](TfEditCookie ec) {
        TF_SELECTION sel = {};
        ULONG fetched = 0;
        if (FAILED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) || fetched != 1) {
            return E_FAIL;
        }
        ComPtr<ITfRange> range;
        range.Attach(sel.range);
        ComPtr<ITfReadOnlyProperty> prop;
        if (FAILED(pic->GetAppProperty(kPropInputScope, &prop)) || !prop) {
            return S_OK;
        }
        VARIANT v;
        VariantInit(&v);
        ComPtr<ITfInputScope> scope;
        InputScope* scopes = nullptr;
        UINT count = 0;
        if (SUCCEEDED(prop->GetValue(ec, range.Get(), &v)) && v.vt == VT_UNKNOWN && v.punkVal &&
            SUCCEEDED(v.punkVal->QueryInterface(IID_PPV_ARGS(&scope))) &&
            SUCCEEDED(scope->GetInputScopes(&scopes, &count)) && scopes) {
            for (UINT i = 0; i < count; ++i) {
                switch (scopes[i]) {
                case IS_PASSWORD:
                case IS_NUMERIC_PASSWORD:
                case IS_NUMERIC_PIN:
                case IS_ALPHANUMERIC_PIN:
                case IS_ALPHANUMERIC_PIN_SET:
                    kind = FieldKind::Password;
                    break;
                case IS_PRIVATE:
                    if (kind == FieldKind::Normal) {
                        kind = FieldKind::Private;
                    }
                    break;
                default:
                    break;
                }
            }
            CoTaskMemFree(scopes);
        }
        VariantClear(&v);
        return S_OK;
    });
    // Unknown: it may be private, so do not learn from it.
    return FAILED(hr) ? FieldKind::Private : kind;
}

HRESULT TextService::HandleKeyUp(WPARAM wParam, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    if (wParam != VK_SHIFT && wParam != VK_CONTROL) {
        return S_OK;
    }
    const UINT key = GetTickCount64() - tapDownTick_ < kTapMaxMs ? tapKey_ : 0;
    tapKey_ = 0;  // Windows asks OnTestKeyUp first, then OnKeyUp: act once.
    if (key != 0 && !MouseButtonUsed()) {  // Shift+click is not a tap.
        TapModifier(key);
    }
    return S_OK;
}

void TextService::TapModifier(UINT vk) {
    EngineOutput out;
    if (vk == VK_LSHIFT || vk == VK_RSHIFT) {
        const ShiftAction action = vk == VK_LSHIFT ? options_.leftShift : options_.rightShift;
        if (action == ShiftAction::ToggleChinese) {
            ToggleChinese();
        }
        if (action != ShiftAction::CommitBeforeCursor) {
            return;
        }
        out = engine_.CommitBeforeCursor(Now());
        if (!out.consumed) {
            return;
        }
    } else if (!engine_.RestoreChanges(vk == VK_LCONTROL)) {
        return;
    }
    ComPtr<ITfContext> ctx = compositionContext_ ? compositionContext_ : FocusContext();
    if (ctx) {
        ApplyOutput(ctx.Get(), out);
    }
    if (!out.commit.empty()) {
        SaveUserData(false);
    }
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    return HandleKeyDown(pic, wParam, lParam, true, pfEaten);
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    return HandleKeyDown(pic, wParam, lParam, false, pfEaten);
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext*, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    return HandleKeyUp(wParam, pfEaten);
}

STDMETHODIMP TextService::OnKeyUp(ITfContext*, WPARAM wParam, LPARAM, BOOL* pfEaten) {
    return HandleKeyUp(wParam, pfEaten);
}

STDMETHODIMP TextService::OnPreservedKey(ITfContext*, REFGUID rguid, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    // Shift+Space never reaches OnKeyDown, so releasing Shift afterwards must
    // not count as a lone Shift tap (which would also switch 中/英).
    tapKey_ = 0;
    if (IsEqualGUID(rguid, GUID_NovaPreservedKeyFullShape)) {
        ToggleFullShape();
        *pfEaten = TRUE;
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// Document updates

ComPtr<ITfContext> TextService::FocusContext() const {
    ComPtr<ITfContext> ctx;
    if (!threadMgr_) {
        return ctx;
    }
    ComPtr<ITfDocumentMgr> doc;
    if (SUCCEEDED(threadMgr_->GetFocus(&doc)) && doc) {
        doc->GetTop(&ctx);
    }
    return ctx;
}

void TextService::ApplyOutput(ITfContext* pic, const EngineOutput& out) {
    if (!pic) {
        return;
    }
    ComPtr<TextService> self(this);
    ComPtr<ITfContext> ctx(pic);
    std::u16string commit = out.commit;
    const size_t caretBack = out.caretBack;
    EditSession::Request(pic, clientId_, TF_ES_READWRITE, [self, ctx, commit, caretBack](TfEditCookie ec) {
        if (!commit.empty()) {
            self->CommitText(ec, ctx.Get(), commit, caretBack);
        }
        if (self->engine_.IsComposing() || !self->failedReading_.empty()) {
            InlineText in = self->MakeInlineText();
            if (in.text.empty()) {  // 傳統模式 with nothing to show: keep a block so the composition stays.
                in = {u"\u3000", 1, 0, 1};
            }
            self->SetCompositionText(ec, ctx.Get(), in);
        } else if (self->composition_) {
            self->EndComposition(ec, true);
        }
        RECT rc;
        bool haveAnchor = self->GetAnchorRect(ec, ctx.Get(), &rc);
        self->UpdateCandidateWindow(haveAnchor ? &rc : nullptr);
        return S_OK;
    });
}

bool TextService::StartComposition(TfEditCookie ec, ITfContext* pic) {
    ComPtr<ITfInsertAtSelection> insert;
    ComPtr<ITfContextComposition> contextComposition;
    if (FAILED(pic->QueryInterface(IID_PPV_ARGS(&insert))) ||
        FAILED(pic->QueryInterface(IID_PPV_ARGS(&contextComposition)))) {
        return false;
    }
    ComPtr<ITfRange> range;
    if (FAILED(insert->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, &range)) || !range) {
        return false;
    }
    ComPtr<ITfComposition> composition;
    if (FAILED(contextComposition->StartComposition(ec, range.Get(), static_cast<ITfCompositionSink*>(this),
                                                    &composition)) ||
        !composition) {
        return false;
    }
    composition_ = composition;
    compositionContext_ = pic;

    TF_SELECTION sel = {};
    sel.range = range.Get();
    sel.style.ase = TF_AE_NONE;
    sel.style.fInterimChar = FALSE;
    pic->SetSelection(ec, 1, &sel);
    AdviseLayoutSink(pic);
    return true;
}

TextService::InlineText TextService::MakeInlineText() const {
    if (!options_.traditionalLook) {
        if (engine_.ReadingText().empty() && !failedReading_.empty()) {
            // A code with no character stays, in red, until the next key.
            InlineText in;
            in.text = engine_.CompositionText(failedReading_);
            in.caret = engine_.CaretOffset(failedReading_.size());
            in.highlightLength = failedReading_.size();
            in.highlightStart = in.caret - failedReading_.size();
            in.kind = InlineText::Kind::Error;
            in.changed = engine_.ChangedRanges(failedReading_.size());
            return in;
        }
        // The radicals (or the ` input) being typed, in their colour.
        InlineText in;
        in.text = engine_.CompositionText();
        in.caret = engine_.CaretOffset();
        in.highlightLength = engine_.ReadingText().size();
        in.highlightStart = in.caret - in.highlightLength;
        in.kind = InlineText::Kind::Code;
        in.changed = engine_.ChangedRanges(in.highlightLength);
        return in;
    }
    // 傳統模式: the radicals go to the reading box. In the document the code
    // being typed is a highlighted block: the chosen candidate while the
    // list is open, otherwise a full-width space. The rows of the ` menu are
    // hints for the balloon, not text to type.
    std::u16string code;
    if (!engine_.ReadingText().empty()) {
        if (!engine_.InPrefixMenu() && engine_.CandidatesVisible() &&
            engine_.Selection() < engine_.Candidates().size()) {
            code = engine_.Candidates()[engine_.Selection()].text;
        }
        if (code.empty()) {
            code = u"\u3000";
        }
    } else if (!failedReading_.empty()) {
        code = u"\u3000";
    }
    InlineText in;
    in.text = engine_.CompositionText(code);
    in.caret = engine_.CaretOffset(code.size());
    in.highlightLength = code.size();
    in.highlightStart = in.caret - code.size();
    in.changed = engine_.ChangedRanges(code.size());
    return in;
}

void TextService::SetCompositionText(TfEditCookie ec, ITfContext* pic, const InlineText& in) {
    if (!composition_ && !StartComposition(ec, pic)) {
        return;
    }
    ComPtr<ITfRange> range;
    if (FAILED(composition_->GetRange(&range))) {
        return;
    }
    const std::u16string& text = in.text;
    range->SetText(ec, 0, AsWide(text), static_cast<LONG>(text.size()));

    ComPtr<ITfProperty> attr;
    if (inputAttributeAtom_ != TF_INVALID_GUIDATOM && SUCCEEDED(pic->GetProperty(GUID_PROP_ATTRIBUTE, &attr))) {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = static_cast<LONG>(inputAttributeAtom_);
        attr->SetValue(ec, range.Get(), &v);
        const TfGuidAtom highlightAtom = in.kind == InlineText::Kind::Error  ? errorAttributeAtom_
                                         : in.kind == InlineText::Kind::Code ? codeAttributeAtom_
                                                                             : targetAttributeAtom_;
        auto mark = [&](size_t start, size_t length, TfGuidAtom atom) {
            ComPtr<ITfRange> block;
            if (length == 0 || start + length > text.size() || atom == TF_INVALID_GUIDATOM ||
                FAILED(range->Clone(&block))) {
                return;
            }
            LONG moved = 0;
            block->Collapse(ec, TF_ANCHOR_START);
            block->ShiftEnd(ec, static_cast<LONG>(start + length), &moved, nullptr);
            block->ShiftStart(ec, static_cast<LONG>(start), &moved, nullptr);
            v.lVal = static_cast<LONG>(atom);
            attr->SetValue(ec, block.Get(), &v);
        };
        for (const auto& [start, length] : in.changed) {
            mark(start, length, targetAttributeAtom_);
        }
        mark(in.highlightStart, in.highlightLength, highlightAtom);
    }

    // Caret inside the composition (sentence mode lets the user move it).
    compositionCaret_ = std::min(in.caret, text.size());
    ComPtr<ITfRange> caret;
    if (SUCCEEDED(range->Clone(&caret))) {
        caret->Collapse(ec, TF_ANCHOR_START);
        LONG moved = 0;
        LONG shift = static_cast<LONG>(compositionCaret_);
        caret->ShiftEnd(ec, shift, &moved, nullptr);
        caret->ShiftStart(ec, shift, &moved, nullptr);
        TF_SELECTION sel = {};
        sel.range = caret.Get();
        sel.style.ase = TF_AE_NONE;
        sel.style.fInterimChar = FALSE;
        pic->SetSelection(ec, 1, &sel);
    }
}

// Whether the application uses the old IMM32 interface, which Windows
// translates to TSF. There the caret always ends up behind committed text.
static bool IsImm32Context(ITfContext* pic) {
    TF_STATUS status = {};
    return SUCCEEDED(pic->GetStatus(&status)) && (status.dwStaticFlags & TF_SS_TRANSITORY);
}

// Presses ← `count` times in the focused window of this thread. The keys queue
// behind the committed text and before what the user types next. Posting
// WM_KEYDOWN instead does not work: it arrives before the text.
static void PressLeft(size_t count) {
    if (!GetFocus() || GetWindowThreadProcessId(GetForegroundWindow(), nullptr) != GetCurrentThreadId()) {
        return;
    }
    for (int vk : {VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN}) {
        if (GetAsyncKeyState(vk) & 0x8000) {
            return;  // It would be a shortcut or a selection.
        }
    }
    std::vector<INPUT> keys(count * 2);
    for (size_t i = 0; i < keys.size(); ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = VK_LEFT;
        keys[i].ki.wScan = 0x4B;
        keys[i].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | (i % 2 ? KEYEVENTF_KEYUP : 0);
    }
    if (!keys.empty()) {
        SendInput(static_cast<UINT>(keys.size()), keys.data(), sizeof(INPUT));
    }
}

// Puts the caret `back` UTF-16 units before the end of `range`.
static void SetCaretBeforeEnd(TfEditCookie ec, ITfContext* pic, ITfRange* range, size_t back) {
    ComPtr<ITfRange> caret;
    if (FAILED(range->Clone(&caret))) {
        return;
    }
    caret->Collapse(ec, TF_ANCHOR_END);
    if (back) {
        LONG moved = 0;
        caret->ShiftStart(ec, -static_cast<LONG>(back), &moved, nullptr);
        caret->Collapse(ec, TF_ANCHOR_START);
    }
    TF_SELECTION sel = {};
    sel.range = caret.Get();
    sel.style.ase = TF_AE_NONE;
    pic->SetSelection(ec, 1, &sel);
}

void TextService::CommitText(TfEditCookie ec, ITfContext* pic, const std::u16string& text, size_t caretBack) {
    if (caretBack && IsImm32Context(pic)) {
        CommitText(ec, pic, text, 0);
        PressLeft(CodePoints(std::u16string_view(text).substr(text.size() - caretBack)).size());
        return;
    }
    if (!composition_ && !StartComposition(ec, pic)) {
        // The document refused a composition; insert directly instead.
        ComPtr<ITfInsertAtSelection> insert;
        ComPtr<ITfRange> range;
        if (SUCCEEDED(pic->QueryInterface(IID_PPV_ARGS(&insert))) &&
            SUCCEEDED(insert->InsertTextAtSelection(ec, 0, AsWide(text), static_cast<LONG>(text.size()), &range)) &&
            range) {
            SetCaretBeforeEnd(ec, pic, range.Get(), caretBack);
        }
        return;
    }
    ComPtr<ITfRange> range;
    if (SUCCEEDED(composition_->GetRange(&range))) {
        range->SetText(ec, 0, AsWide(text), static_cast<LONG>(text.size()));
        ComPtr<ITfProperty> attr;
        if (SUCCEEDED(pic->GetProperty(GUID_PROP_ATTRIBUTE, &attr))) {
            attr->Clear(ec, range.Get());
        }
        SetCaretBeforeEnd(ec, pic, range.Get(), caretBack);
    }
    EndComposition(ec, false);
}

// Turns the composition text in `range` into plain `text` by replacing only the
// part that differs (the radicals), so that the caret stays where it is.
static void KeepText(TfEditCookie ec, ITfContext* pic, ITfRange* range, const std::u16string& text) {
    wchar_t buffer[256];
    ULONG length = 0;
    if (FAILED(range->GetText(ec, 0, buffer, ARRAYSIZE(buffer), &length))) {
        return;
    }
    if (length == 0) {
        return;  // The application has already removed the text.
    }
    ComPtr<ITfProperty> attr;
    if (SUCCEEDED(pic->GetProperty(GUID_PROP_ATTRIBUTE, &attr))) {
        attr->Clear(ec, range);
    }

    const std::wstring_view before(buffer, length);
    const std::wstring_view after(AsWide(text), text.size());
    if (before == after) {
        return;
    }
    const size_t shorter = std::min(before.size(), after.size());
    size_t head = 0, tail = 0;
    while (head < shorter && before[head] == after[head]) {
        ++head;
    }
    while (tail < shorter - head && before[before.size() - 1 - tail] == after[after.size() - 1 - tail]) {
        ++tail;
    }

    ComPtr<ITfRange> changed;
    LONG moved = 0;
    if (FAILED(range->Clone(&changed)) ||
        FAILED(changed->ShiftStart(ec, static_cast<LONG>(head), &moved, nullptr)) ||
        FAILED(changed->ShiftEnd(ec, -static_cast<LONG>(tail), &moved, nullptr))) {
        return;
    }
    changed->SetText(ec, 0, after.data() + head, static_cast<LONG>(after.size() - head - tail));
}

void TextService::FinishComposition() {
    // Capture the composition itself: the session may run asynchronously,
    // after our own state has moved on.
    ComPtr<ITfComposition> composition = composition_;
    ComPtr<ITfContext> ctx = compositionContext_;
    composition_.Reset();
    compositionContext_.Reset();
    failedReading_.clear();
    UnadviseLayoutSink();
    const std::u16string text = engine_.Finish(Now());
    if (!composition || !ctx) {
        return;
    }
    EditSession::Request(ctx.Get(), clientId_, TF_ES_READWRITE, [composition, ctx, text](TfEditCookie ec) {
        ComPtr<ITfRange> range;
        if (SUCCEEDED(composition->GetRange(&range))) {
            KeepText(ec, ctx.Get(), range.Get(), text);
        }
        composition->EndComposition(ec);
        return S_OK;
    });
}

void TextService::EndComposition(TfEditCookie ec, bool clearText) {
    if (!composition_) {
        return;
    }
    ComPtr<ITfComposition> composition = composition_;
    composition_.Reset();
    if (clearText) {
        ComPtr<ITfRange> range;
        if (SUCCEEDED(composition->GetRange(&range))) {
            range->SetText(ec, 0, L"", 0);
        }
    }
    composition->EndComposition(ec);
    compositionContext_.Reset();
}

// Screen rectangle of `range`, or false when the application has no layout for it.
static bool RangeRect(TfEditCookie ec, ITfContextView* view, ITfRange* range, RECT* rc) {
    BOOL clipped = FALSE;
    RECT r = {};
    HRESULT hr = view->GetTextExt(ec, range, &r, &clipped);
    if (FAILED(hr) || hr == TF_E_NOLAYOUT) {
        return false;
    }
    if (r.top == 0 && r.bottom == 0 && r.left == 0 && r.right == 0) {
        return false;
    }
    if (r.bottom <= r.top) {
        return false;
    }
    *rc = r;
    return true;
}

bool TextService::GetAnchorRect(TfEditCookie ec, ITfContext* pic, RECT* rc) {
    ComPtr<ITfContextView> view;
    if (FAILED(pic->GetActiveView(&view)) || !view) {
        return false;
    }
    ComPtr<ITfRange> range;
    if (composition_) {
        composition_->GetRange(&range);
        // Follow the caret inside the composition, not its start: the window
        // goes where the user is typing or choosing (sentence mode).
        ComPtr<ITfRange> caret;
        if (range && SUCCEEDED(range->Clone(&caret))) {
            LONG moved = 0;
            const LONG offset = static_cast<LONG>(compositionCaret_);
            caret->Collapse(ec, TF_ANCHOR_START);
            // The end first: moving the start past it would take it along.
            caret->ShiftEnd(ec, offset, &moved, nullptr);
            caret->ShiftStart(ec, offset, &moved, nullptr);
            if (RangeRect(ec, view.Get(), caret.Get(), rc)) {
                rc->right = rc->left;
                return true;
            }
            // Some applications have no rectangle for an empty range: use the
            // right edge of the character before the caret instead.
            if (offset > 0 && SUCCEEDED(caret->ShiftStart(ec, -1, &moved, nullptr)) && moved == -1 &&
                RangeRect(ec, view.Get(), caret.Get(), rc)) {
                rc->left = rc->right;
                return true;
            }
        }
    } else {
        TF_SELECTION sel = {};
        ULONG fetched = 0;
        if (SUCCEEDED(pic->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched)) && fetched == 1) {
            range.Attach(sel.range);
        }
    }
    if (!range) {
        return false;
    }
    return RangeRect(ec, view.Get(), range.Get(), rc);
}

void TextService::UpdateCandidateWindow(const RECT* anchor) {
    if (!candidateUI_) {
        return;
    }
    ComPtr<ITfContext> ctx = compositionContext_ ? compositionContext_ : FocusContext();
    candidateUI_->SetFailedReading(failedReading_);
    candidateUI_->Update(engine_, anchor, ctx.Get());
}

void TextService::RepositionCandidateWindow(ITfContext* pic) {
    if (!pic || !candidateUI_ || !candidateUI_->IsVisible()) {
        return;
    }
    ComPtr<TextService> self(this);
    ComPtr<ITfContext> ctx(pic);
    EditSession::Request(pic, clientId_, TF_ES_READ, [self, ctx](TfEditCookie ec) {
        RECT rc;
        if (self->candidateUI_ && self->GetAnchorRect(ec, ctx.Get(), &rc)) {
            self->candidateUI_->Move(rc);
        }
        return S_OK;
    });
}

STDMETHODIMP TextService::OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition) {
    // The application ended our composition (e.g. the user clicked away).
    // Keep the converted sentence, but not the half-typed radicals.
    ComPtr<ITfComposition> composition = composition_;
    ComPtr<ITfContext> ctx = compositionContext_;
    composition_.Reset();
    compositionContext_.Reset();
    failedReading_.clear();
    const std::u16string text = engine_.Finish(Now());
    if (composition && ctx && pComposition) {
        ComPtr<ITfRange> range;
        if (SUCCEEDED(pComposition->GetRange(&range))) {
            KeepText(ecWrite, ctx.Get(), range.Get(), text);
        }
    }
    UnadviseLayoutSink();
    UpdateCandidateWindow(nullptr);
    return S_OK;
}

void TextService::AdviseLayoutSink(ITfContext* pic) {
    if (layoutContext_.Get() == pic) {
        return;
    }
    UnadviseLayoutSink();
    ComPtr<ITfSource> source;
    if (SUCCEEDED(pic->QueryInterface(IID_PPV_ARGS(&source))) &&
        SUCCEEDED(source->AdviseSink(IID_ITfTextLayoutSink, static_cast<ITfTextLayoutSink*>(this), &layoutCookie_))) {
        layoutContext_ = pic;
    } else {
        layoutCookie_ = TF_INVALID_COOKIE;
    }
}

void TextService::UnadviseLayoutSink() {
    if (layoutContext_ && layoutCookie_ != TF_INVALID_COOKIE) {
        ComPtr<ITfSource> source;
        if (SUCCEEDED(layoutContext_.As(&source))) {
            source->UnadviseSink(layoutCookie_);
        }
    }
    layoutContext_.Reset();
    layoutCookie_ = TF_INVALID_COOKIE;
}

STDMETHODIMP TextService::OnLayoutChange(ITfContext* pic, TfLayoutCode lcode, ITfContextView*) {
    if (lcode == TF_LC_CHANGE) {
        RepositionCandidateWindow(pic);
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// Commands from the candidate window and language bar

void TextService::SelectCandidate(size_t index) {
    EngineOutput out = engine_.Select(index, Now());
    ComPtr<ITfContext> ctx = compositionContext_ ? compositionContext_ : FocusContext();
    if (out.consumed && ctx) {
        ApplyOutput(ctx.Get(), out);
        SaveUserData(false);
    }
}

void TextService::SetCandidateSelection(size_t index) {
    engine_.SetSelection(index);
    RefreshComposition();
}

void TextService::ChangePage(long delta) {
    long page = static_cast<long>(engine_.CurrentPage()) + delta;
    if (page < 0) {
        return;
    }
    engine_.SetPage(static_cast<size_t>(page));
    RefreshComposition();
}

void TextService::RefreshComposition() {
    // 傳統模式 shows the chosen candidate in the document, so a new
    // selection changes the composition, not just the list.
    ComPtr<ITfContext> ctx = compositionContext_;
    if (options_.traditionalLook && ctx && engine_.IsComposing()) {
        ApplyOutput(ctx.Get(), EngineOutput{});
    } else {
        UpdateCandidateWindow(nullptr);
    }
}

void TextService::CancelComposition() {
    engine_.Reset();
    failedReading_.clear();
    ComPtr<ITfContext> ctx = compositionContext_ ? compositionContext_ : FocusContext();
    if (ctx) {
        ApplyOutput(ctx.Get(), EngineOutput{});
    } else {
        UpdateCandidateWindow(nullptr);
    }
}

void TextService::ToggleChinese() {
    EngineOutput out = engine_.SetChinese(!engine_.Chinese());
    ComPtr<ITfContext> ctx = compositionContext_ ? compositionContext_ : FocusContext();
    if (ctx) {
        ApplyOutput(ctx.Get(), out);
    } else {
        UpdateCandidateWindow(nullptr);
    }
    ModeChanged();
}

void TextService::ToggleFullShape() {
    engine_.SetFullShape(!engine_.FullShape());
    ModeChanged();
}

void TextService::ToggleChinesePunct() {
    engine_.SetChinesePunct(!engine_.ChinesePunct());
    ModeChanged();
}

void TextService::ToggleSimplified() {
    ReloadOptionsIfChanged(false);  // Saving writes every setting.
    options_.outputSimplified = !options_.outputSimplified;
    engine_.SetOptions(options_);
    if (!IsSecureMode() && SaveOptions(options_)) {
        optionsRevision_ = OptionsRevision();
    }
    UpdateCandidateWindow(nullptr);
    if (langBarButton_) {
        langBarButton_->Update();
    }
}

void TextService::DisablePrefixHints() {
    ReloadOptionsIfChanged(false);  // Saving writes every setting.
    options_.prefixHints = false;
    engine_.SetOptions(options_);
    if (candidateUI_) {
        candidateUI_->SetOptions(options_);
    }
    if (!IsSecureMode() && SaveOptions(options_)) {
        optionsRevision_ = OptionsRevision();
    }
    UpdateCandidateWindow(nullptr);
}

void TextService::OpenSettings() {
    if (!IsSecureMode()) {
        LaunchSettings(nullptr);
    }
}

void TextService::OpenUserPhrases() {
    if (!IsSecureMode()) {
        LaunchSettings(nullptr, L"/userwords");
    }
}

void TextService::OpenInputPad() {
    if (!IsSecureMode()) {
        LaunchSettings(nullptr, L"/handwriting");
    }
}

// The visible top-level window of `hwnd`, or null. The hidden owner of the
// taskbar menu does not count: it may get a text field from Windows, too.
static HWND VisibleRoot(HWND hwnd) {
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    return root && IsWindowVisible(root) ? root : nullptr;
}

static HWND WindowOfContext(ITfContext* ctx) {
    HWND hwnd = nullptr;
    ComPtr<ITfContextView> view;
    if (!ctx || FAILED(ctx->GetActiveView(&view)) || !view || FAILED(view->GetWnd(&hwnd))) {
        return nullptr;
    }
    return VisibleRoot(hwnd);
}

void TextService::RememberWindow(ITfDocumentMgr* doc) {
    ComPtr<ITfContext> ctx;
    if (doc) {
        doc->GetTop(&ctx);
    }
    HWND hwnd = WindowOfContext(ctx.Get());
    if (!hwnd && doc) {
        hwnd = VisibleRoot(GetFocus());  // Some applications do not tell their window.
    }
    if (hwnd) {
        lastWindow_ = hwnd;
    }
}

HWND TextService::DocumentWindow() const {
    // Not simply the foreground window: clicking the taskbar icon may already
    // have made that the taskbar.
    if (HWND hwnd = WindowOfContext(FocusContext().Get())) {
        return hwnd;
    }
    HWND front = VisibleRoot(GetForegroundWindow());
    DWORD pid = 0;
    const DWORD thread = front ? GetWindowThreadProcessId(front, &pid) : 0;
    if (thread == GetCurrentThreadId()) {
        return front;
    }
    // The classic taskbar of StartAllBack takes the focus from the text field
    // when it is clicked. In Explorer it even belongs to the same process.
    // Compare the process, as the handle may be used again after the window is
    // gone; the thread can be another one, as in the Notepad of Windows 11.
    DWORD lastPid = 0;
    if (VisibleRoot(lastWindow_)) {
        GetWindowThreadProcessId(lastWindow_, &lastPid);
    }
    if (lastPid == GetCurrentProcessId()) {
        return lastWindow_;
    }
    return pid == GetCurrentProcessId() ? front : nullptr;
}

void TextService::ModeChanged() {
    SyncCompartmentsFromEngine();
    if (langBarButton_) {
        langBarButton_->Update();
    }
}

// ---------------------------------------------------------------------------
// Compartments: keyboard open/close and input mode conversion. Windows 11
// reads these for the taskbar input indicator.

DWORD TextService::ReadCompartment(REFGUID guid) const {
    ComPtr<ITfCompartmentMgr> mgr;
    ComPtr<ITfCompartment> c;
    if (!threadMgr_ || FAILED(threadMgr_.As(&mgr)) || FAILED(mgr->GetCompartment(guid, &c))) {
        return 0;
    }
    VARIANT v;
    VariantInit(&v);
    if (FAILED(c->GetValue(&v)) || v.vt != VT_I4) {
        return 0;
    }
    return static_cast<DWORD>(v.lVal);
}

void TextService::WriteCompartment(REFGUID guid, DWORD value) {
    ComPtr<ITfCompartmentMgr> mgr;
    ComPtr<ITfCompartment> c;
    if (!threadMgr_ || FAILED(threadMgr_.As(&mgr)) || FAILED(mgr->GetCompartment(guid, &c))) {
        return;
    }
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = static_cast<LONG>(value);
    c->SetValue(clientId_, &v);
}

void TextService::SyncCompartmentsFromEngine() {
    updatingCompartments_ = true;
    DWORD conversion = 0;
    if (engine_.Chinese()) {
        conversion |= TF_CONVERSIONMODE_NATIVE;
    }
    if (engine_.FullShape()) {
        conversion |= TF_CONVERSIONMODE_FULLSHAPE;
    }
    if (engine_.ChinesePunct()) {
        conversion |= TF_CONVERSIONMODE_SYMBOL;
    }
    WriteCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, 1);
    WriteCompartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, conversion);
    updatingCompartments_ = false;
}

void TextService::ApplyModeFromCompartments() {
    bool open = ReadCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE) != 0;
    DWORD conversion = ReadCompartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION);
    bool chinese = open && (conversion & TF_CONVERSIONMODE_NATIVE);
    if (chinese != engine_.Chinese()) {
        EngineOutput out = engine_.SetChinese(chinese);
        ComPtr<ITfContext> ctx = compositionContext_ ? compositionContext_ : FocusContext();
        if (ctx) {
            ApplyOutput(ctx.Get(), out);
        }
    }
    engine_.SetFullShape((conversion & TF_CONVERSIONMODE_FULLSHAPE) != 0);
    engine_.SetChinesePunct((conversion & TF_CONVERSIONMODE_SYMBOL) != 0);
    if (langBarButton_) {
        langBarButton_->Update();
    }
}

void TextService::InitCompartments() {
    SyncCompartmentsFromEngine();
    ComPtr<ITfCompartmentMgr> mgr;
    if (!threadMgr_ || FAILED(threadMgr_.As(&mgr))) {
        return;
    }
    auto advise = [&](REFGUID guid, DWORD* cookie) {
        ComPtr<ITfCompartment> c;
        ComPtr<ITfSource> source;
        if (SUCCEEDED(mgr->GetCompartment(guid, &c)) && SUCCEEDED(c.As(&source))) {
            source->AdviseSink(IID_ITfCompartmentEventSink, static_cast<ITfCompartmentEventSink*>(this), cookie);
        }
    };
    advise(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &openCloseCookie_);
    advise(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, &conversionCookie_);
}

void TextService::UninitCompartments() {
    ComPtr<ITfCompartmentMgr> mgr;
    if (threadMgr_ && SUCCEEDED(threadMgr_.As(&mgr))) {
        auto unadvise = [&](REFGUID guid, DWORD cookie) {
            ComPtr<ITfCompartment> c;
            ComPtr<ITfSource> source;
            if (cookie != TF_INVALID_COOKIE && SUCCEEDED(mgr->GetCompartment(guid, &c)) && SUCCEEDED(c.As(&source))) {
                source->UnadviseSink(cookie);
            }
        };
        unadvise(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openCloseCookie_);
        unadvise(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, conversionCookie_);
    }
    openCloseCookie_ = conversionCookie_ = TF_INVALID_COOKIE;
}

STDMETHODIMP TextService::OnChange(REFGUID rguid) {
    // A starting application (Edge) may have the mode cleared before any text
    // field has the focus. That is not the user's choice: keep the starting mode,
    // which OnSetFocus() writes back.
    if (updatingCompartments_ || !modeSettled_) {
        return S_OK;
    }
    if (IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE) ||
        IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION)) {
        ApplyModeFromCompartments();
    }
    return S_OK;
}

// ---------------------------------------------------------------------------
// Display attributes

STDMETHODIMP TextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (!ppEnum) {
        return E_INVALIDARG;
    }
    *ppEnum = new (std::nothrow) nova::EnumDisplayAttributeInfo();
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP TextService::GetDisplayAttributeInfo(REFGUID guidInfo, ITfDisplayAttributeInfo** ppInfo) {
    if (!ppInfo) {
        return E_INVALIDARG;
    }
    *ppInfo = nullptr;
    const ULONG kind = DisplayAttributeInfo::KindOf(guidInfo);
    if (kind >= DisplayAttributeInfo::kCount) {
        return E_INVALIDARG;
    }
    *ppInfo = new (std::nothrow) DisplayAttributeInfo(kind);
    return *ppInfo ? S_OK : E_OUTOFMEMORY;
}

// ---------------------------------------------------------------------------
// Function provider: lets Windows open our settings ("Options" button).

STDMETHODIMP TextService::GetType(GUID* pguid) {
    if (!pguid) {
        return E_INVALIDARG;
    }
    *pguid = CLSID_NovaTextService;
    return S_OK;
}

STDMETHODIMP TextService::GetDescription(BSTR* pbstrDesc) {
    if (!pbstrDesc) {
        return E_INVALIDARG;
    }
    *pbstrDesc = SysAllocString(kServiceName);
    return *pbstrDesc ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP TextService::GetFunction(REFGUID rguid, REFIID riid, IUnknown** ppunk) {
    if (!ppunk) {
        return E_INVALIDARG;
    }
    *ppunk = nullptr;
    if (!IsEqualGUID(rguid, GUID_NULL)) {
        return E_NOINTERFACE;
    }
    if (riid == IID_ITfFnConfigure) {
        return QueryInterface(riid, reinterpret_cast<void**>(ppunk));
    }
    return E_NOINTERFACE;
}

STDMETHODIMP TextService::GetDisplayName(BSTR* pbstrName) {
    if (!pbstrName) {
        return E_INVALIDARG;
    }
    *pbstrName = SysAllocString(kServiceName);
    return *pbstrName ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP TextService::Show(HWND hwndParent, LANGID, REFGUID) {
    if (IsSecureMode()) {
        return E_ACCESSDENIED;
    }
    LaunchSettings(hwndParent);
    return S_OK;
}

// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Profiles: 倉頡 and 速成

STDMETHODIMP TextService::OnActivated(DWORD dwProfileType, LANGID, REFCLSID clsid, REFGUID, REFGUID guidProfile,
                                      HKL, DWORD dwFlags) {
    if (dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR && (dwFlags & TF_IPSINK_FLAG_ACTIVE) &&
        IsEqualCLSID(clsid, CLSID_NovaTextService)) {
        SetQuick(IsEqualGUID(guidProfile, GUID_NovaQuickProfile));
    }
    return S_OK;
}

void TextService::SetQuick(bool quick) {
    if (quick == quick_) {
        return;
    }
    quick_ = quick;
    FinishComposition();
    options_.quick = quick_;
    engine_.SetOptions(options_);
    UpdateCandidateWindow(nullptr);
    if (langBarButton_) {
        langBarButton_->Update();
    }
}

void TextService::ReloadOptionsIfChanged(bool force) {
    DWORD rev = OptionsRevision();
    if (!force && rev == optionsRevision_) {
        return;
    }
    if (composition_ || engine_.IsComposing()) {
        FinishComposition();  // Typed with the old settings.
    }
    optionsRevision_ = rev;
    SharedData::Get().CheckHistoryEpoch();
    options_ = LoadOptions();
    options_.quick = quick_;
    const bool codeChanged = SetCodeColor(options_.codeColor);
    const bool errorChanged = SetErrorColor(options_.errorColor);
    const bool useChanged = SetUseCodeColors(options_.useCodeColors);
    if (codeChanged || errorChanged || useChanged) {
        // Applications cache display attributes: tell them the colour changed.
        ComPtr<ITfDisplayAttributeMgr> attributes;
        if (SUCCEEDED(CoCreateInstance(CLSID_TF_DisplayAttributeMgr, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&attributes)))) {
            attributes->OnUpdateInfo();
        }
    }
    engine_.SetOptions(options_);
    if (candidateUI_) {
        candidateUI_->SetOptions(options_);
    }
    if (langBarButton_) {
        langBarButton_->Update();  // 中 / 簡 may have changed.
    }
}

void TextService::SaveUserData(bool force) {
    if (IsSecureMode()) {
        return;  // Never write learning data on the logon screen.
    }
    SharedData::Get().SaveHistory(force);
}

}  // namespace nova
