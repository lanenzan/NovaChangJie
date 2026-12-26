#include "pch.h"

#include "HandwritingWindow.xaml.h"
#if __has_include("HandwritingWindow.g.cpp")
#include "HandwritingWindow.g.cpp"
#endif

#include <algorithm>

#include "NovaIds.h"
#include "SettingsStore.h"
#include "Unicode.h"
#include "WindowHelpers.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Input::Inking;
using winrt::Windows::Foundation::IAsyncOperation;
using winrt::Windows::Foundation::Point;

namespace winrt::NovaSettings::implementation {

namespace {

constexpr int kWidth = 900, kHeight = 324, kTitleHeight = 32;  // DIPs.

// The last window of another program that had the focus. Clicks normally leave
// the focus there; if this window gets it anyway, it goes back before typing.
HWND g_target = nullptr;
HWND g_pad = nullptr;

bool IsOwnWindow(HWND hwnd) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
}

void CALLBACK OnForeground(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD, DWORD) {
    if (!hwnd || IsOwnWindow(hwnd)) {
        return;
    }
    g_target = hwnd;
    // Windows can move this window behind the one that comes to the front, such
    // as the 使用者造詞工具, although it is marked as always on top.
    if (g_pad) {
        NovaUi::RaiseInputPad(g_pad);
    }
}

LRESULT CALLBACK PadProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    if (msg == WM_NCDESTROY) {
        g_pad = nullptr;
        RemovePropW(hwnd, NovaUi::kInputPadProp);
        RemoveWindowSubclass(hwnd, PadProc, id);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

bool FocusTarget() {
    HWND now = GetForegroundWindow();
    if (now && !IsOwnWindow(now)) {
        return true;
    }
    if (!IsWindow(g_target)) {
        return false;
    }
    SetForegroundWindow(g_target);
    for (int i = 0; i < 20 && GetForegroundWindow() != g_target; ++i) {
        Sleep(5);
    }
    return GetForegroundWindow() == g_target;
}

void Send(std::vector<INPUT>& inputs) {
    if (!inputs.empty() && FocusTarget()) {
        SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
    }
}

void TypeText(std::wstring_view text) {
    std::vector<INPUT> inputs;
    // The input method finishes its sentence on this key, before the text.
    INPUT finish{};
    finish.type = INPUT_KEYBOARD;
    finish.ki.wVk = nova::kFinishKey;
    inputs.push_back(finish);
    finish.ki.dwFlags = KEYEVENTF_KEYUP;
    inputs.push_back(finish);
    for (wchar_t c : text) {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wScan = c;
        in.ki.dwFlags = KEYEVENTF_UNICODE;
        inputs.push_back(in);
        in.ki.dwFlags |= KEYEVENTF_KEYUP;
        inputs.push_back(in);
    }
    Send(inputs);
}

void TypeKey(WORD vk) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = vk;
    in.ki.wScan = static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    if (vk == VK_DELETE || (vk >= VK_LEFT && vk <= VK_DOWN)) {
        in.ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    }
    std::vector<INPUT> inputs{in};
    in.ki.dwFlags |= KEYEVENTF_KEYUP;
    inputs.push_back(in);
    Send(inputs);
}

bool IsHan(char32_t c) {
    return (c >= 0x3400 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF);
}

bool IsTraditionalChinese(std::wstring_view name) {
    for (std::wstring_view part : {L"繁體", L"繁体", L"Traditional", L"台灣", L"香港"}) {
        if (name.find(part) != std::wstring_view::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

void HandwritingWindow::InitializeComponent() {
    HandwritingWindowT::InitializeComponent();
    OnForeground(nullptr, 0, GetForegroundWindow(), 0, 0, 0, 0);
    HWINEVENTHOOK hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnForeground, 0, 0,
                                         WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    Closed([hook](auto&&, auto&&) {
        if (hook) {
            UnhookWinEvent(hook);
        }
    });

    NovaUi::SetupWindow(*this, TitleBar(), kWidth, kHeight);
    TitleIcon().Source(Media::Imaging::BitmapImage(
        Windows::Foundation::Uri(L"file:///" + NovaUi::AppDir() + L"Assets\\NovaChangJie.ico")));

    // A tool window: always on top, never active, near the bottom of the screen.
    auto appWindow = AppWindow();
    if (auto presenter = appWindow.Presenter().try_as<Microsoft::UI::Windowing::OverlappedPresenter>()) {
        presenter.IsAlwaysOnTop(true);
        presenter.IsResizable(false);
        presenter.IsMaximizable(false);
        presenter.IsMinimizable(false);
    }
    HWND hwnd = NovaUi::WindowHandle(*this);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) | WS_EX_NOACTIVATE);
    SetWindowSubclass(hwnd, PadProc, 1, 0);
    SetPropW(hwnd, NovaUi::kInputPadProp, hwnd);  // For RaiseInputPad() in another process.
    // The client area must hold the content whatever the frame's thickness.
    const double scale = GetDpiForWindow(hwnd) / 96.0;
    auto work = Microsoft::UI::Windowing::DisplayArea::GetFromWindowId(
                    appWindow.Id(), Microsoft::UI::Windowing::DisplayAreaFallback::Nearest)
                    .WorkArea();
    const int width = std::min(static_cast<int>(kWidth * scale), work.Width);
    const int title = static_cast<int>(kTitleHeight * scale);
    // On a small screen the content shrinks in proportion (the Viewbox).
    const int height = std::min(title + static_cast<int>((kHeight - kTitleHeight) * (width / double{kWidth})), work.Height);
    appWindow.ResizeClient({width, height});
    // With the content in the title bar, ResizeClient still adds the caption's height: take it off again.
    RECT client{};
    if (GetClientRect(hwnd, &client)) {
        auto outer = appWindow.Size();
        appWindow.Resize({outer.Width + width - client.right, outer.Height + height - client.bottom});
    }
    auto size = appWindow.Size();
    appWindow.Move({work.X + std::max(0, (work.Width - size.Width) / 2),
                    work.Y + std::max(0, work.Height - size.Height - static_cast<int>(24 * scale))});

    ReadOptions();
    ShowCandidates();
    ShowMode();
    LoadCodes();
}

void HandwritingWindow::ShowPad() {
    AppWindow().Show(false);
    g_pad = NovaUi::WindowHandle(*this);
}

void HandwritingWindow::ReadOptions() {
    revision_ = nova::OptionsRevision();
    const nova::Options options = nova::LoadOptions();
    cj3_ = options.version == nova::CangjieVersion::V3;
    charset_ = options.charset;
}

// The settings may have changed since this window was last used.
void HandwritingWindow::Root_PointerEntered(IInspectable const&, PointerArgs const&) {
    if (drawing_ || nova::OptionsRevision() == revision_) {
        return;
    }
    const nova::Charset charset = charset_;
    const bool cj3 = cj3_;
    ReadOptions();
    if (cj3 != cj3_) {
        LastTyped().Text(L"");
        if (!candidates_.empty()) {
            ShowCandidates();
        }
    }
    if (charset != charset_ && (mode_ == Strokes || mode_ == Radical)) {
        ShowMode();
    }
}

// Read in the background, the small file first; each then refreshes what is
// already shown.
fire_and_forget HandwritingWindow::LoadCodes() {
    auto strong = get_strong();
    apartment_context ui;
    co_await resume_background();
    hanzi_.Load(NovaUi::InstallDir() + L"nova-hanzi.txt");
    co_await ui;
    hanziReady_ = true;
    if (mode_ == Strokes || mode_ == Radical) {
        ShowMode();
    }
    co_await resume_background();
    codes_.Load(NovaUi::InstallDir() + L"nova.dict");
    co_await ui;
    codesReady_ = true;
    if (!candidates_.empty()) {
        ShowCandidates();
    }
}

// ---- Drawing ----

void HandwritingWindow::AddPoint(Point p) {
    p.X = std::clamp(p.X, 0.0f, static_cast<float>(Ink().ActualWidth()));
    p.Y = std::clamp(p.Y, 0.0f, static_cast<float>(Ink().ActualHeight()));
    Stroke& stroke = strokes_.back();
    if (!stroke.empty() && stroke.back() == p) {
        return;
    }
    stroke.push_back(p);
    auto line = Ink().Children().GetAt(Ink().Children().Size() - 1).as<Shapes::Polyline>();
    line.Points().Append(p);
}

void HandwritingWindow::Ink_PointerPressed(IInspectable const&, PointerArgs const& e) {
    auto point = e.GetCurrentPoint(Ink());
    if (drawing_ || !point.Properties().IsLeftButtonPressed()) {
        return;
    }
    if (typed_) {
        ClearInk();
    }
    if (!Ink().CapturePointer(e.Pointer())) {
        return;
    }
    drawing_ = true;
    pointer_ = point.PointerId();
    Shapes::Polyline line;
    line.Style(Root().Resources().Lookup(box_value(L"InkStyle")).as<Microsoft::UI::Xaml::Style>());
    Ink().Children().Append(line);
    strokes_.emplace_back();
    // A second point right beside the first makes a tap visible as a dot.
    const Point p = point.Position();
    AddPoint(p);
    AddPoint({p.X + 0.5f, p.Y + 0.5f});
    e.Handled(true);
}

void HandwritingWindow::Ink_PointerMoved(IInspectable const&, PointerArgs const& e) {
    if (!drawing_ || e.Pointer().PointerId() != pointer_) {
        return;
    }
    auto points = e.GetIntermediatePoints(Ink());  // Newest first.
    for (uint32_t i = points.Size(); i-- > 0;) {
        AddPoint(points.GetAt(i).Position());
    }
    e.Handled(true);
}

// Also the end of a cancelled or interrupted stroke: what was drawn stays.
void HandwritingWindow::Ink_PointerReleased(IInspectable const&, PointerArgs const& e) {
    if (!drawing_ || e.Pointer().PointerId() != pointer_) {
        return;
    }
    drawing_ = false;  // First: releasing the capture comes back here.
    Ink().ReleasePointerCapture(e.Pointer());
    Recognize();
}

void HandwritingWindow::ClearInk() {
    drawing_ = false;
    typed_ = false;
    strokes_.clear();
    Ink().Children().Clear();
}

void HandwritingWindow::Undo_Click(IInspectable const&, ClickArgs const&) {
    if (strokes_.empty()) {
        return;
    }
    drawing_ = false;
    typed_ = false;
    strokes_.pop_back();
    Ink().Children().RemoveAtEnd();
    Recognize();
}

void HandwritingWindow::Clear_Click(IInspectable const&, ClickArgs const&) {
    ClearInk();
    Recognize();
}

void HandwritingWindow::Recognize_Click(IInspectable const&, ClickArgs const&) { Recognize(); }

// ---- Recognition ----

// The recognizers to try: the one that worked before, else the traditional
// Chinese one, else all of them (its name may be in another language). Looked
// up each time until one works, so installing it while the window is open is enough.
std::vector<InkRecognizer> HandwritingWindow::FindRecognizers() {
    if (recognizer_) {
        return {recognizer_};
    }
    std::vector<InkRecognizer> all;
    for (auto const& r : container_.GetRecognizers()) {
        if (IsTraditionalChinese(r.Name())) {
            return {r};
        }
        all.push_back(r);
    }
    return all;
}

// The single characters recognized in the current ink. False when no installed
// recognizer reads Chinese. again_ may be set while this waits.
IAsyncOperation<bool> HandwritingWindow::RecognizeInk(std::vector<hstring>& found) {
    auto strong = get_strong();
    InkStrokeContainer ink;
    InkStrokeBuilder builder;
    for (const Stroke& stroke : strokes_) {
        ink.AddStroke(builder.CreateStroke(single_threaded_vector<Point>(Stroke(stroke))));
    }
    for (InkRecognizer const& r : FindRecognizers()) {
        container_.SetDefaultRecognizer(r);
        auto results = co_await container_.RecognizeAsync(ink, InkRecognitionTarget::All);
        bool chinese = r == recognizer_ || IsTraditionalChinese(r.Name());
        found.clear();
        for (auto const& result : results) {
            for (hstring const& text : result.GetTextCandidates()) {
                const auto points = nova::CodePoints(NovaUi::U16(text));
                if (points.size() != 1 || text == L" ") {
                    continue;
                }
                chinese = chinese || IsHan(points.front());
                if (std::find(found.begin(), found.end(), text) == found.end()) {
                    found.push_back(text);
                }
            }
        }
        if (chinese) {
            recognizer_ = r;
            co_return true;
        }
        if (again_) {
            co_return true;  // The ink changed: the caller starts over.
        }
    }
    found.clear();
    co_return false;
}

fire_and_forget HandwritingWindow::Recognize() {
    auto strong = get_strong();
    if (busy_) {  // One at a time; the running one starts over with the new ink.
        again_ = true;
        co_return;
    }
    busy_ = true;
    do {
        again_ = false;
        std::vector<hstring> found;
        bool installed = true;
        hstring error;
        try {
            if (!strokes_.empty()) {
                installed = co_await RecognizeInk(found);
            }
        } catch (hresult_error const& e) {
            error = L"無法辨識：" + e.message();
            recognizer_ = nullptr;  // It may have been removed.
        }
        if (again_) {
            continue;
        }
        candidates_ = std::move(found);
        if (!error.empty()) {
            candidates_.clear();
            ShowMessage(error);
        } else if (!installed) {
            ShowMessage(L"尚未安裝 Windows 的中文 (繁體) 手寫辨識。\n請在語言設定的「中文 (繁體)」語言選項中下載「手寫」。", true);
        } else {
            ShowCandidates();
        }
    } while (again_);
    busy_ = false;
}

void HandwritingWindow::ShowMessage(hstring const& text, bool offerInstall) {
    Candidates().Children().Clear();
    MessageText().Text(text);
    InstallButton().Visibility(offerInstall ? Visibility::Visible : Visibility::Collapsed);
    MessagePanel().Visibility(Visibility::Visible);
}

void HandwritingWindow::ShowCandidates() {
    if (candidates_.empty()) {
        ShowMessage(strokes_.empty() ? L"請在左邊寫一個字" : L"找不到相符的字");
        return;
    }
    MessagePanel().Visibility(Visibility::Collapsed);
    Candidates().Children().Clear();
    for (hstring const& text : candidates_) {
        const hstring code = CodeOf(text);
        Button button = TextButton(text, code);
        button.Click([weak = get_weak()](auto&&, auto&&) {
            if (auto self = weak.get()) {
                self->typed_ = true;
            }
        });
        Candidates().Children().Append(button);
    }
}

// A button that types `text`, with its 字根 underneath when there are any.
Button HandwritingWindow::TextButton(hstring const& text, hstring const& code) {
    TextBlock character;
    character.Text(text);
    character.FontSize(24);
    character.HorizontalAlignment(HorizontalAlignment::Center);
    StackPanel panel;
    panel.Children().Append(character);
    if (!code.empty()) {
        TextBlock caption;
        caption.Style(Root().Resources().Lookup(box_value(L"CodeStyle")).as<Microsoft::UI::Xaml::Style>());
        caption.Text(code);
        panel.Children().Append(caption);
    }
    Button button;
    button.Style(Root().Resources().Lookup(box_value(L"PadButtonStyle")).as<Microsoft::UI::Xaml::Style>());
    button.Margin({2, 2, 2, 2});
    button.Padding({0, 0, 0, 0});
    button.Content(panel);
    Automation::AutomationProperties::SetName(button, code.empty() ? text : text + L" " + code);
    button.Click([text](auto&&, auto&&) { TypeText(text); });
    return button;
}

void HandwritingWindow::Install_Click(IInspectable const&, ClickArgs const&) {
    NovaUi::OpenWithShell(L"ms-settings:regionlanguage");
}

// ---- Symbols, modes and keys ----

namespace {

struct SymbolGroup {
    const wchar_t* name;
    std::wstring_view characters;
    wchar_t first = 0, last = 0;  // Or a whole Unicode range.
};

const SymbolGroup kSymbolGroups[] = {
    {L"標點符號", L"，、。．；：？！…‥—–～·‧「」『』（）〔〕［］｛｝【】〖〗《》〈〉“”‘’〝〞﹏＿"},
    {L"特殊符號", L"○●△▲□■◇◆☆★◎▽▼⊙※§¶†‡♀♂♠♥♦♣♪♫☎✓✗→←↑↓↔↕↗↘↙↖⇒⇔①②③④⑤⑥⑦⑧⑨⑩〃々〆〇＃＆＊＠"},
    {L"數學符號", L"＋－×÷±∓＝≠≡≈≒＜＞≦≧≪≫∞√∛∑∏∫∮∂∇∠⊥∥∟⊿∵∴∈∉∋⊂⊃⊆⊇∪∩∅∀∃∧∨¬∝½⅓¼¾⅔"},
    {L"單位符號", L"＄￥€￡￠₩℃℉°′″％‰℅№℡"},
    {L"繪圖符號", {}, 0x2500, 0x259F},
    {L"計量符號", L"㎜㎝㎞㎡㎥㎎㎏㏄㏎㏑㏒㏕㎖㎗㎘㎐㎑㎒㎓㎾㎽℧ΩμÅ"},
    {L"希臘字母", L"ΑΒΓΔΕΖΗΘΙΚΛΜΝΞΟΠΡΣΤΥΦΧΨΩαβγδεζηθικλμνξοπρςστυφχψω"},
    {L"注音符號", L"ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦㄧㄨㄩˉˊˇˋ˙"},
    {L"平假名", {}, 0x3041, 0x3096},
    {L"片假名", {}, 0x30A1, 0x30FC},
};

hstring Count(int strokes) { return to_hstring(strokes) + L" 劃"; }

void Select(ComboBox const& box, std::vector<hstring> const& items, int selected) {
    box.Items().Clear();
    for (hstring const& item : items) {
        box.Items().Append(box_value(item));
    }
    box.IsEnabled(!items.empty());  // Not to be opened while the data loads.
    box.SelectedIndex(items.empty() ? -1 : std::clamp(selected, 0, static_cast<int>(items.size()) - 1));
}

}  // namespace

hstring HandwritingWindow::CodeOf(hstring const& text) const {
    if (!codesReady_ || text.empty()) {
        return {};
    }
    auto codes = codes_.Codes(nova::CodePoints(NovaUi::U16(text)).front(), cj3_);
    return codes && !codes->empty() ? NovaUi::H(nova::RadicalsOf(codes->front())) : hstring{};
}

void HandwritingWindow::Mode_Click(IInspectable const& sender, ClickArgs const&) {
    const Primitives::ToggleButton buttons[] = {HandwritingMode(), StrokeMode(), RadicalMode(), SymbolMode()};
    for (int i = 0; i < ModeCount; ++i) {
        const bool chosen = sender == buttons[i].as<IInspectable>();
        buttons[i].IsChecked(chosen);
        if (chosen) {
            mode_ = static_cast<Mode>(i);
        }
    }
    ShowMode();
}

void HandwritingWindow::ShowMode() {
    constexpr const wchar_t* pages[] = {L"手寫識別", L"筆劃查詢", L"部首查詢", L"符號查詢"};
    const hstring title = hstring(NovaUi::kPadTitle) + L" - " + pages[mode_];
    Title(title);
    TitleText().Text(title);
    HandwritingPage().Visibility(mode_ == Handwriting ? Visibility::Visible : Visibility::Collapsed);
    BrowsePage().Visibility(mode_ == Handwriting ? Visibility::Collapsed : Visibility::Visible);
    if (mode_ == Handwriting) {
        return;
    }
    const auto radicalOnly = mode_ == Radical ? Visibility::Visible : Visibility::Collapsed;
    RestLabel().Visibility(radicalOnly);
    RestBox().Visibility(radicalOnly);
    RadicalPane().Visibility(radicalOnly);
    FilterLabel().Text(mode_ == Strokes ? L"總筆劃" : mode_ == Radical ? L"部首筆劃"
                                                                       : L"符號類別");

    filterValues_.clear();
    std::vector<hstring> items;
    if (mode_ == Symbol) {
        for (auto const& group : kSymbolGroups) {
            items.push_back(group.name);
        }
    } else if (hanziReady_) {
        filterValues_ = mode_ == Strokes ? hanzi_.StrokeCounts(charset_) : hanzi_.RadicalStrokeCounts();
        for (int n : filterValues_) {
            items.push_back(Count(n));
        }
    }
    filling_ = true;
    Select(FilterBox(), items, filter_[mode_]);
    filling_ = false;
    if (mode_ == Radical) {
        FillRadicals();
    } else {
        FillCharacters();
    }
}

void HandwritingWindow::FillRadicals() {
    radicalValues_.clear();
    auto items = single_threaded_vector<IInspectable>();
    const int i = FilterBox().SelectedIndex();
    if (i >= 0) {
        for (auto const& radical : hanzi_.Radicals()) {
            if (radical.strokes != filterValues_[i]) {
                continue;
            }
            radicalValues_.push_back(radical.number);
            items.Append(box_value(radical.text));
        }
    }
    filling_ = true;
    Radicals().ItemsSource(items);
    Radicals().SelectedIndex(radicalValues_.empty() ? -1 : 0);
    filling_ = false;
    FillRest();
}

void HandwritingWindow::FillRest() {
    restValues_.clear();
    std::vector<hstring> items;
    const int i = Radicals().SelectedIndex();
    if (i >= 0) {
        restValues_ = hanzi_.RestCounts(radicalValues_[i], charset_);
        for (int n : restValues_) {
            items.push_back(Count(n));
        }
        restValues_.insert(restValues_.begin(), -1);
        items.insert(items.begin(), L"全部");
    }
    filling_ = true;
    Select(RestBox(), items, 0);
    filling_ = false;
    FillCharacters();
}

void HandwritingWindow::FillCharacters() {
    std::vector<IInspectable> items;
    const int i = FilterBox().SelectedIndex();
    if (mode_ == Symbol && i >= 0) {
        const SymbolGroup& group = kSymbolGroups[i];
        for (wchar_t c : group.characters) {
            items.push_back(box_value(hstring(&c, 1)));
        }
        for (wchar_t c = group.first; c && c <= group.last; ++c) {
            items.push_back(box_value(hstring(&c, 1)));
        }
    } else if (mode_ == Strokes && i >= 0) {
        for (auto const& text : hanzi_.WithStrokes(filterValues_[i], charset_)) {
            items.push_back(box_value(text));
        }
    } else if (mode_ == Radical && Radicals().SelectedIndex() >= 0 && RestBox().SelectedIndex() >= 0) {
        for (auto const& text :
             hanzi_.WithRadical(radicalValues_[Radicals().SelectedIndex()], restValues_[RestBox().SelectedIndex()],
                                charset_)) {
            items.push_back(box_value(text));
        }
    }
    BrowseMessage().Text(!items.empty() ? L"" : hanziReady_ ? L"找不到 nova-hanzi.txt，無法查詢。"
                                                            : L"載入中…");
    Characters().ItemsSource(single_threaded_vector(std::move(items)));
}

void HandwritingWindow::Filter_SelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) {
    if (filling_ || FilterBox().SelectedIndex() < 0) {
        return;
    }
    filter_[mode_] = FilterBox().SelectedIndex();
    if (mode_ == Radical) {
        FillRadicals();
    } else {
        FillCharacters();
    }
}

void HandwritingWindow::Radicals_SelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) {
    if (!filling_) {
        FillRest();
    }
}

void HandwritingWindow::Rest_SelectionChanged(IInspectable const&, SelectionChangedEventArgs const&) {
    if (!filling_) {
        FillCharacters();
    }
}

void HandwritingWindow::Characters_ItemClick(IInspectable const&, ItemClickEventArgs const& e) {
    const hstring text = unbox_value<hstring>(e.ClickedItem());
    TypeText(text);
    const hstring code = CodeOf(text);
    LastTyped().Text(code.empty() ? text : text + L"　" + code);
}

void HandwritingWindow::Key_Click(IInspectable const& sender, ClickArgs const&) {
    TypeKey(static_cast<WORD>(_wtoi(unbox_value<hstring>(sender.as<FrameworkElement>().Tag()).c_str())));
}

}  // namespace winrt::NovaSettings::implementation
