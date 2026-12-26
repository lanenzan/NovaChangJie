// NovaChangJie settings - entry point.
//
// NovaChangJieSettingsUI.exe              the settings window
// NovaChangJieSettingsUI.exe /userwords   the 使用者造詞工具
// NovaChangJieSettingsUI.exe /handwriting the 輸入法整合器
// NovaChangJieSettingsUI.exe /add-keyboard | /remove-keyboard [langid...]
#include "pch.h"

#include "Keyboard.h"

// The XAML start-up code, generated because of DISABLE_XAML_GENERATED_MAIN.
int __stdcall wXamlGeneratedMain();

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    // The installer's switches show no window, so XAML is not started for them.
    int argc = 0;
    if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        const std::vector<std::wstring> args(argv, argv + argc);
        LocalFree(argv);
        if (args.size() >= 2 && (args[1] == L"/add-keyboard" || args[1] == L"/remove-keyboard")) {
            return NovaUi::ManageKeyboard(args[1] == L"/add-keyboard", {args.begin() + 2, args.end()});
        }
    }
    return wXamlGeneratedMain();
}
