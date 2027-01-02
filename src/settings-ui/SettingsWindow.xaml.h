#pragma once

#include "SettingsWindow.g.h"

#include "Options.h"

namespace winrt::NovaSettings::implementation {

struct SettingsWindow : SettingsWindowT<SettingsWindow> {
    SettingsWindow() = default;
    void InitializeComponent();

    void Nav_SelectionChanged(Microsoft::UI::Xaml::Controls::NavigationView const&,
                              Microsoft::UI::Xaml::Controls::NavigationViewSelectionChangedEventArgs const&);
    fire_and_forget ClearHistory_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
    fire_and_forget ResetOptions_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OpenUserWords_Click(IInspectable const&, Microsoft::UI::Xaml::RoutedEventArgs const&);
    void OpenDoc_Click(IInspectable const& sender, Microsoft::UI::Xaml::RoutedEventArgs const&);

private:
    using Toggle = std::pair<Microsoft::UI::Xaml::Controls::ToggleSwitch, bool nova::Options::*>;
    std::vector<Toggle> Toggles();
    // Loads the settings again if another program saved them.
    void Reload();
    // Changes one setting and saves.
    template <typename T>
    void Change(T nova::Options::* field, T value);
    // Shows options_ in every control.
    void ShowOptions();
    void Bind();
    bool Save();
    void UpdateDependents();
    void ShowColors();
    void BindColor(Microsoft::UI::Xaml::Controls::Flyout const& flyout,
                   Microsoft::UI::Xaml::Controls::ColorPicker const& picker,
                   Microsoft::UI::Xaml::Controls::Border const& swatch,
                   Microsoft::UI::Xaml::Controls::Button const& reset, uint32_t nova::Options::* field);
    void ShowStatus(hstring const& message, Microsoft::UI::Xaml::Controls::InfoBarSeverity severity);

    nova::Options options_;
    DWORD revision_ = 0;    // OptionsRevision() of options_.
    bool showing_ = false;  // ShowOptions is setting the controls.
    bool granted_ = false;  // App containers may read the settings.
    bool dialogOpen_ = false;
};

}  // namespace winrt::NovaSettings::implementation

namespace winrt::NovaSettings::factory_implementation {

struct SettingsWindow : SettingsWindowT<SettingsWindow, implementation::SettingsWindow> {};

}  // namespace winrt::NovaSettings::factory_implementation
