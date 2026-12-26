// NovaChangJie settings - the user's keyboard list, for the installer.
#include "pch.h"

#include "Keyboard.h"

#include "NovaIds.h"

using namespace nova;

namespace NovaUi {

namespace {

// Whether "0404:{clsid}{profile}" is already in one of the user's languages
// (HKCU\Control Panel\International\User Profile\<tag>, e.g. zh-Hant-TW).
bool InUserLanguageList(const std::wstring& item) {
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\International\\User Profile", 0, KEY_READ, &root) !=
        ERROR_SUCCESS) {
        return false;
    }
    bool found = false;
    wchar_t tag[128];
    for (DWORD i = 0; !found; ++i) {
        DWORD len = ARRAYSIZE(tag);
        if (RegEnumKeyExW(root, i, tag, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            break;
        }
        found = RegGetValueW(root, tag, item.c_str(), RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    }
    RegCloseKey(root);
    return found;
}

}  // namespace

// Adds NovaChangJie to (or removes it from) the current user's keyboard list
// through InstallLayoutOrTip in input.dll, the documented API for this. Used by
// the installer: "/add-keyboard" and "/remove-keyboard", optionally followed
// by language IDs such as "0404 0C04" (default: zh-TW only for adding, every
// registered language for removing).
int ManageKeyboard(bool add, std::vector<std::wstring> langs) {
    using InstallLayoutOrTipFn = BOOL(WINAPI*)(LPCWSTR, DWORD);
    constexpr DWORD kIlotUninstall = 0x00000001;
    HMODULE input = LoadLibraryExW(L"input.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto install = input ? reinterpret_cast<InstallLayoutOrTipFn>(GetProcAddress(input, "InstallLayoutOrTip"))
                         : nullptr;
    if (!install) {
        if (input) {
            FreeLibrary(input);
        }
        return 2;
    }
    wchar_t clsid[64], profile[64], quick[64];
    StringFromGUID2(kTextServiceClsid, clsid, ARRAYSIZE(clsid));
    StringFromGUID2(kProfileGuid, profile, ARRAYSIZE(profile));
    StringFromGUID2(kQuickProfileGuid, quick, ARRAYSIZE(quick));

    if (langs.empty()) {
        if (add) {
            langs.push_back(L"0404");
        } else {
            for (LANGID id : kLangIds) {
                wchar_t buf[8];
                swprintf_s(buf, L"%04X", id);
                langs.push_back(buf);
            }
        }
    }
    std::wstring spec;
    for (const std::wstring& lang : langs) {
        // Both input methods: 倉頡 and 速成.
        for (const wchar_t* p : {profile, quick}) {
            std::wstring item = lang + L":" + clsid + p;
            // Only add what is missing and remove what is there: removing an
            // item from a language the user does not have makes Windows add
            // that language (e.g. an empty zh-HK after uninstalling).
            if (InUserLanguageList(item) == add) {
                continue;
            }
            if (!spec.empty()) {
                spec += L';';
            }
            spec += item;
        }
    }
    BOOL ok = spec.empty() || install(spec.c_str(), add ? 0 : kIlotUninstall);
    FreeLibrary(input);
    return ok ? 0 : 1;
}

}  // namespace NovaUi
