#pragma once

#include "HandwritingWindow.g.h"

#include <array>

#include "HanziData.h"
#include "UserWordsData.h"

namespace winrt::NovaSettings::implementation {

// 輸入法整合器: write a character, pick it from the candidates, and it is typed into
// the program that has the keyboard focus. Recognition is Windows' own
// handwriting recognizer (an optional Windows component).
struct HandwritingWindow : HandwritingWindowT<HandwritingWindow> {
    HandwritingWindow() = default;
    void InitializeComponent();
    // Shows the window without taking the focus.
    void ShowPad();

    using PointerArgs = Microsoft::UI::Xaml::Input::PointerRoutedEventArgs;
    using ClickArgs = Microsoft::UI::Xaml::RoutedEventArgs;
    void Root_PointerEntered(IInspectable const&, PointerArgs const&);
    void Ink_PointerPressed(IInspectable const&, PointerArgs const& e);
    void Ink_PointerMoved(IInspectable const&, PointerArgs const& e);
    void Ink_PointerReleased(IInspectable const&, PointerArgs const& e);
    void Mode_Click(IInspectable const& sender, ClickArgs const&);
    void Filter_SelectionChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
    void Rest_SelectionChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
    void Radicals_SelectionChanged(IInspectable const&, Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const&);
    void Characters_ItemClick(IInspectable const&, Microsoft::UI::Xaml::Controls::ItemClickEventArgs const& e);
    void Recognize_Click(IInspectable const&, ClickArgs const&);
    void Undo_Click(IInspectable const&, ClickArgs const&);
    void Clear_Click(IInspectable const&, ClickArgs const&);
    void Install_Click(IInspectable const&, ClickArgs const&);
    void Key_Click(IInspectable const& sender, ClickArgs const&);

private:
    using Stroke = std::vector<Windows::Foundation::Point>;

    void AddPoint(Windows::Foundation::Point p);
    void ClearInk();
    std::vector<Windows::UI::Input::Inking::InkRecognizer> FindRecognizers();
    Windows::Foundation::IAsyncOperation<bool> RecognizeInk(std::vector<hstring>& found);
    void ReadOptions();
    fire_and_forget Recognize();
    fire_and_forget LoadCodes();
    void ShowCandidates();
    void ShowMessage(hstring const& text, bool offerInstall = false);
    hstring CodeOf(hstring const& text) const;  // Its 字根; empty when unknown.
    void ShowMode();
    void FillRadicals();
    void FillRest();
    void FillCharacters();
    Microsoft::UI::Xaml::Controls::Button TextButton(hstring const& text, hstring const& code);

    std::vector<Stroke> strokes_;  // One per child of Ink.
    uint32_t pointer_ = 0;         // The pointer drawing the current stroke.
    bool drawing_ = false;
    bool typed_ = false;  // A candidate was typed: the next stroke starts a new character.

    Windows::UI::Input::Inking::InkRecognizerContainer container_;
    Windows::UI::Input::Inking::InkRecognizer recognizer_{nullptr};  // The one that reads Chinese, once known.
    bool busy_ = false;   // A recognition is running...
    bool again_ = false;  // ...and the ink changed since it started.
    std::vector<hstring> candidates_;

    enum Mode {
        Handwriting,
        Strokes,
        Radical,
        Symbol,
        ModeCount
    };
    Mode mode_ = Handwriting;
    std::array<int, ModeCount> filter_{0, 0, 0, 0};  // Selected FilterBox item per mode.
    bool filling_ = false;                           // Ignore selection events while lists are filled.
    std::vector<int> filterValues_;                  // Stroke counts behind FilterBox (筆劃, 部首).
    std::vector<int> radicalValues_;                 // Radical numbers behind Radicals.
    std::vector<int> restValues_;                    // Stroke counts behind RestBox; -1 = all.
    HanziData hanzi_;

    nova::CodeTable codes_;
    // Loaded, or found missing. Until then only the background thread touches them.
    bool hanziReady_ = false;
    bool codesReady_ = false;
    // From the settings, as of revision_.
    DWORD revision_ = 0;
    bool cj3_ = false;
    nova::Charset charset_ = nova::Charset::All;
};

}  // namespace winrt::NovaSettings::implementation

namespace winrt::NovaSettings::factory_implementation {

struct HandwritingWindow : HandwritingWindowT<HandwritingWindow, implementation::HandwritingWindow> {};

}  // namespace winrt::NovaSettings::factory_implementation
