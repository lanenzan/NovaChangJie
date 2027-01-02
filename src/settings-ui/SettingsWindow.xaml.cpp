#include "pch.h"

#include "SettingsWindow.xaml.h"
#if __has_include("SettingsWindow.g.cpp")
#include "SettingsWindow.g.cpp"
#endif

#include <array>

#include "App.xaml.h"
#include "SettingsStore.h"
#include "WindowHelpers.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;
using namespace winrt::Microsoft::UI::Xaml::Controls;

namespace winrt::NovaSettings::implementation {

namespace {

constexpr std::array<uint32_t, 5> kPageSizes = {5, 6, 7, 8, 9};
constexpr std::array<uint32_t, 8> kFontSizes = {14, 16, 18, 20, 22, 24, 28, 32};

template <size_t N>
int IndexOf(const std::array<uint32_t, N>& values, uint32_t v) {
    int index = 0;
    for (size_t i = 0; i < N; ++i) {
        if (values[i] <= v) {
            index = static_cast<int>(i);
        }
    }
    return index;
}

Windows::UI::Color ToColor(uint32_t colorref) {
    return {255, static_cast<uint8_t>(colorref & 0xFF), static_cast<uint8_t>((colorref >> 8) & 0xFF),
            static_cast<uint8_t>((colorref >> 16) & 0xFF)};
}

uint32_t ToColorRef(Windows::UI::Color c) {
    return static_cast<uint32_t>(c.R) | (static_cast<uint32_t>(c.G) << 8) | (static_cast<uint32_t>(c.B) << 16);
}

Media::Imaging::BitmapImage AppIcon() {
    std::wstring path = NovaUi::AppDir() + L"Assets\\NovaChangJie.ico";
    return Media::Imaging::BitmapImage(Windows::Foundation::Uri(L"file:///" + path));
}

}  // namespace

void SettingsWindow::InitializeComponent() {
    SettingsWindowT::InitializeComponent();
    Title(NovaUi::kSettingsTitle);
    NovaUi::SetupWindow(*this, TitleBar(), 1000, 760);
    TitleIcon().Source(AppIcon());
    AboutIcon().Source(AppIcon());
    VersionText().Text(hstring(L"版本 ") + NOVA_VERSION);
    revision_ = nova::OptionsRevision();
    options_ = nova::LoadOptions();
    ShowOptions();
    Bind();
    // The taskbar menu can change settings while this window is open.
    Activated([this](auto&&, WindowActivatedEventArgs const& args) {
        if (args.WindowActivationState() != WindowActivationState::Deactivated) {
            Reload();
        }
    });
}

void SettingsWindow::Reload() {
    const DWORD revision = nova::OptionsRevision();
    if (revision == revision_) {
        return;
    }
    revision_ = revision;
    options_ = nova::LoadOptions();
    ShowOptions();
}

template <typename T>
void SettingsWindow::Change(T nova::Options::* field, T value) {
    if (options_.*field == value) {
        return;
    }
    Reload();  // Saving writes every setting: keep what was changed elsewhere.
    options_.*field = value;
    ShowOptions();
    Save();
}

std::vector<SettingsWindow::Toggle> SettingsWindow::Toggles() {
    return {
        {StartFullShape(), &nova::Options::startFullShape},
        {ChinesePunctuation(), &nova::Options::chinesePunctuation},
        {CtrlPunctuation(), &nova::Options::ctrlPunctuation},
        {Beep(), &nova::Options::beep},
        {OutputSimplified(), &nova::Options::outputSimplified},
        {SentenceMode(), &nova::Options::sentenceMode},
        {CodeCandidates(), &nova::Options::codeCandidates},
        {Prediction(), &nova::Options::prediction},
        {Association(), &nova::Options::association},
        {ZWildcard(), &nova::Options::zWildcard},
        {SpaceCommits(), &nova::Options::spaceCommits},
        {PunctuationCommits(), &nova::Options::punctuationCommits},
        {EscapeCommits(), &nova::Options::escapeCommits},
        {ChangeHints(), &nova::Options::changeHints},
        {AutoCommitUnique(), &nova::Options::autoCommitUnique},
        {AutoCommitOnOverflow(), &nova::Options::autoCommitOnOverflow},
        {PrefixHints(), &nova::Options::prefixHints},
        {ShowLetters(), &nova::Options::showLetters},
        {UseCodeColors(), &nova::Options::useCodeColors},
        {Learning(), &nova::Options::learning},
        {WordPairs(), &nova::Options::wordPairs},
        {NeuralRerank(), &nova::Options::neuralRerank},
    };
}

void SettingsWindow::ShowOptions() {
    showing_ = true;
    auto shown = wil::scope_exit([this] { showing_ = false; });
    for (const auto& [toggle, field] : Toggles()) {
        toggle.IsOn(options_.*field);
    }
    StartMode().SelectedIndex(options_.startInChinese ? 0 : 1);
    LeftShiftBox().SelectedIndex(static_cast<int>(options_.leftShift));
    RightShiftBox().SelectedIndex(static_cast<int>(options_.rightShift));
    SwitchKeyBox().SelectedIndex(static_cast<int>(options_.switchKey));
    PrefixKeyBox().SelectedIndex(static_cast<int>(options_.prefixKey));
    CharsetBox().SelectedIndex(static_cast<int>(options_.charset));
    VersionBox().SelectedIndex(static_cast<int>(options_.version));
    CodeHintsBox().SelectedIndex(static_cast<int>(options_.codeHints));
    LayoutBox().SelectedIndex(static_cast<int>(options_.layout));
    LookBox().SelectedIndex(options_.traditionalLook ? 1 : 0);
    PageSizeBox().SelectedIndex(IndexOf(kPageSizes, options_.pageSize));
    FontSizeBox().SelectedIndex(IndexOf(kFontSizes, options_.fontSize));
    OrderBox().SelectedIndex(options_.order == nova::CandidateOrder::Traditional ? 1 : 0);
    ShowColors();
    UpdateDependents();
}

// Every control saves as soon as it changes, like Windows Settings; the text
// service picks the change up the next time it is used.
void SettingsWindow::Bind() {
    for (const auto& [toggle, field] : Toggles()) {
        toggle.Toggled([this, toggle, field](auto&&, auto&&) {
            if (!showing_) {
                Change(field, toggle.IsOn());
            }
        });
    }
    // `field` gets the value for the chosen index.
    auto onCombo = [this](ComboBox const& box, auto field, auto value) {
        box.SelectionChanged([this, box, field, value](auto&&, auto&&) {
            const int i = box.SelectedIndex();
            if (i >= 0 && !showing_) {
                Change(field, value(i));
            }
        });
    };
    onCombo(StartMode(), &nova::Options::startInChinese, [](int i) { return i == 0; });
    onCombo(LeftShiftBox(), &nova::Options::leftShift, [](int i) { return static_cast<nova::ShiftAction>(i); });
    onCombo(RightShiftBox(), &nova::Options::rightShift, [](int i) { return static_cast<nova::ShiftAction>(i); });
    onCombo(SwitchKeyBox(), &nova::Options::switchKey, [](int i) { return static_cast<nova::SwitchKey>(i); });
    onCombo(PrefixKeyBox(), &nova::Options::prefixKey, [](int i) { return static_cast<nova::PrefixKey>(i); });
    onCombo(CharsetBox(), &nova::Options::charset, [](int i) { return static_cast<nova::Charset>(i); });
    onCombo(VersionBox(), &nova::Options::version, [](int i) { return static_cast<nova::CangjieVersion>(i); });
    onCombo(CodeHintsBox(), &nova::Options::codeHints, [](int i) { return static_cast<nova::CodeHints>(i); });
    onCombo(LayoutBox(), &nova::Options::layout, [](int i) { return static_cast<nova::CandidateLayout>(i); });
    onCombo(LookBox(), &nova::Options::traditionalLook, [](int i) { return i == 1; });
    onCombo(PageSizeBox(), &nova::Options::pageSize, [](int i) { return kPageSizes[i]; });
    onCombo(FontSizeBox(), &nova::Options::fontSize, [](int i) { return kFontSizes[i]; });
    onCombo(OrderBox(), &nova::Options::order, [](int i) {
        return i == 1 ? nova::CandidateOrder::Traditional : nova::CandidateOrder::Frequency;
    });

    // 字根 colours: saved when the picker closes, not on every drag.
    BindColor(CodeColorFlyout(), CodeColorPicker(), CodeColorSwatch(), CodeColorReset(), &nova::Options::codeColor);
    BindColor(ErrorColorFlyout(), ErrorColorPicker(), ErrorColorSwatch(), ErrorColorReset(),
              &nova::Options::errorColor);
}

void SettingsWindow::BindColor(Flyout const& flyout, ColorPicker const& picker, Border const& swatch,
                               Button const& reset, uint32_t nova::Options::* field) {
    flyout.Opening([this, picker, field](auto&&, auto&&) { picker.Color(ToColor(options_.*field)); });
    picker.ColorChanged([swatch](auto&&, ColorChangedEventArgs const& e) {
        swatch.Background(Media::SolidColorBrush(e.NewColor()));
    });
    flyout.Closed([this, picker, field](auto&&, auto&&) {
        Change(field, ToColorRef(picker.Color()));
    });
    reset.Click([picker, flyout, field](auto&&, auto&&) {
        picker.Color(ToColor(nova::Options().*field));
        flyout.Hide();
    });
}

void SettingsWindow::ShowColors() {
    CodeColorSwatch().Background(Media::SolidColorBrush(ToColor(options_.codeColor)));
    ErrorColorSwatch().Background(Media::SolidColorBrush(ToColor(options_.errorColor)));
}

bool SettingsWindow::Save() {
    if (!nova::SaveOptions(options_)) {
        ShowStatus(L"無法儲存設定。", InfoBarSeverity::Error);
        return false;
    }
    revision_ = nova::OptionsRevision();
    if (!granted_) {
        nova::GrantAppContainerRead();
        granted_ = true;
    }
    return true;
}

// Options of an option are only available while it is on.
void SettingsWindow::UpdateDependents() {
    CodeCandidates().IsEnabled(options_.sentenceMode);
    SpaceCommits().IsEnabled(options_.sentenceMode);
    PunctuationCommits().IsEnabled(options_.sentenceMode);
    EscapeCommits().IsEnabled(options_.sentenceMode);
    ChangeHints().IsEnabled(options_.sentenceMode);
    SwitchKeyBox().IsEnabled(options_.sentenceMode);
    OrderBox().IsEnabled(options_.learning);
    NeuralRerank().IsEnabled(options_.sentenceMode);
    WordPairs().IsEnabled(options_.sentenceMode);
    CodeColorButton().IsEnabled(options_.useCodeColors);
    ErrorColorButton().IsEnabled(options_.useCodeColors);
}

void SettingsWindow::ShowStatus(hstring const& message, InfoBarSeverity severity) {
    Status().Message(message);
    Status().Severity(severity);
    Status().IsOpen(true);
    // It is at the end of the page, which may be out of view.
    Status().UpdateLayout();
    Status().StartBringIntoView();
}

void SettingsWindow::Nav_SelectionChanged(NavigationView const&, NavigationViewSelectionChangedEventArgs const& args) {
    auto item = args.SelectedItem().try_as<NavigationViewItem>();
    if (!item) {
        return;
    }
    const hstring tag = unbox_value<hstring>(item.Tag());
    const std::pair<const wchar_t*, StackPanel> pages[] = {
        {L"General", GeneralPage()},
        {L"Input", InputPage()},
        {L"Candidates", CandidatesPage()},
        {L"Theme", ThemePage()},
        {L"Dictionary", DictionaryPage()},
        {L"About", AboutPage()},
    };
    for (const auto& [name, page] : pages) {
        page.Visibility(tag == name ? Visibility::Visible : Visibility::Collapsed);
    }
    PageTitle().Text(unbox_value<hstring>(item.Content()));
    Status().IsOpen(false);
    Scroller().ChangeView(nullptr, 0.0, nullptr, true);
}

fire_and_forget SettingsWindow::ClearHistory_Click(IInspectable const&, RoutedEventArgs const&) {
    auto strong = get_strong();
    if (dialogOpen_) {
        co_return;  // Only one dialog can be open.
    }
    dialogOpen_ = true;
    auto closed = wil::scope_exit([this] { dialogOpen_ = false; });
    ContentDialog dialog;
    dialog.XamlRoot(Content().XamlRoot());
    dialog.Title(box_value(L"清除學習紀錄"));
    dialog.Content(box_value(L"確定要清除所有學習紀錄嗎？候選字會還原為預設順序。"));
    dialog.PrimaryButtonText(L"清除");
    dialog.CloseButtonText(L"取消");
    dialog.DefaultButton(ContentDialogButton::Close);
    if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) {
        co_return;
    }
    if (!nova::ClearSavedHistory()) {
        ShowStatus(L"無法清除學習紀錄。", InfoBarSeverity::Error);
        co_return;
    }
    ShowStatus(L"學習紀錄已清除。", InfoBarSeverity::Success);
}

fire_and_forget SettingsWindow::ResetOptions_Click(IInspectable const&, RoutedEventArgs const&) {
    auto strong = get_strong();
    if (dialogOpen_) {
        co_return;  // Only one dialog can be open.
    }
    dialogOpen_ = true;
    auto closed = wil::scope_exit([this] { dialogOpen_ = false; });
    ContentDialog dialog;
    dialog.XamlRoot(Content().XamlRoot());
    dialog.Title(box_value(L"還原預設值"));
    dialog.Content(box_value(L"確定要將所有設定還原為預設值嗎？使用者造詞和學習紀錄會保留。"));
    dialog.PrimaryButtonText(L"還原");
    dialog.CloseButtonText(L"取消");
    dialog.DefaultButton(ContentDialogButton::Close);
    if (co_await dialog.ShowAsync() != ContentDialogResult::Primary) {
        co_return;
    }
    options_ = nova::Options();
    ShowOptions();
    if (Save()) {
        ShowStatus(L"所有設定已還原為預設值。", InfoBarSeverity::Success);
    }
}

void SettingsWindow::OpenUserWords_Click(IInspectable const&, RoutedEventArgs const&) { App::ShowUserWords(); }

void SettingsWindow::OpenDoc_Click(IInspectable const& sender, RoutedEventArgs const&) {
    std::wstring name(unbox_value<hstring>(sender.as<Button>().Tag()));
    std::wstring path = NovaUi::InstallDir() + name;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && name.size() > 4 &&
        name.compare(name.size() - 4, 4, L".txt") == 0) {
        path.resize(path.size() - 4);  // "LICENSE" in a build folder.
    }
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        ShowStatus(hstring(L"找不到 ") + hstring(name) + L"。", InfoBarSeverity::Warning);
        return;
    }
    NovaUi::OpenWithShell(path);
}

}  // namespace winrt::NovaSettings::implementation
