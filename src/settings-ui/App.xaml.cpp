#include "pch.h"

#include "App.xaml.h"
#include "HandwritingWindow.xaml.h"
#include "SettingsWindow.xaml.h"
#include "UserWordsWindow.xaml.h"
#include "WindowHelpers.h"

using namespace winrt;
using namespace winrt::Microsoft::UI::Xaml;

namespace winrt::NovaSettings::implementation {

namespace {

Window g_userWords{nullptr};

}  // namespace

App::App() {
#if defined _DEBUG && !defined DISABLE_XAML_GENERATED_BREAK_ON_UNHANDLED_EXCEPTION
    UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e) {
        if (IsDebuggerPresent()) {
            auto message = e.Message();
            __debugbreak();
        }
    });
#endif
}

// The settings window, the 使用者造詞工具 with /userwords, or the 輸入法整合器 with
// /handwriting (see Main.cpp).
void App::OnLaunched(LaunchActivatedEventArgs const&) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool userWords = argv && argc >= 2 && _wcsicmp(argv[1], L"/userwords") == 0;
    const bool handwriting = argv && argc >= 2 && _wcsicmp(argv[1], L"/handwriting") == 0;
    if (argv) {
        LocalFree(argv);
    }

    if (handwriting) {
        // Already open: bring it to the front, without the focus. (Its title
        // changes with the page, so a mutex, held until exit, marks it.)
        static HANDLE const running = CreateMutexW(nullptr, FALSE, L"Local\\NovaChangJieInputPad");
        if (running && GetLastError() == ERROR_ALREADY_EXISTS) {
            NovaUi::RaiseInputPad();
            Exit();
            return;
        }
        auto pad = make_self<HandwritingWindow>();
        window_ = pad.as<Window>();
        pad->ShowPad();
        return;
    }

    // One window of each kind: bring an open one to the front instead.
    if (NovaUi::ActivateExisting(userWords ? NovaUi::kUserWordsTitle : NovaUi::kSettingsTitle)) {
        Exit();
        return;
    }
    if (userWords) {
        ShowUserWords();
    } else {
        window_ = make<SettingsWindow>();
        window_.Activate();
    }
}

void App::ShowUserWords() {
    if (!g_userWords) {
        // It may be open in another process (started from the language bar).
        if (NovaUi::ActivateExisting(NovaUi::kUserWordsTitle)) {
            return;
        }
        g_userWords = make<UserWordsWindow>();
        g_userWords.Closed([](auto&&, auto&&) { g_userWords = nullptr; });
    }
    g_userWords.Activate();
}

}  // namespace winrt::NovaSettings::implementation
