#include "Globals.h"

#include <shellapi.h>

namespace nova {

HINSTANCE g_hInstance = nullptr;
std::atomic<long> g_dllRefCount{0};

const CLSID CLSID_NovaTextService = kTextServiceClsid;
const GUID GUID_NovaProfile = kProfileGuid;
const GUID GUID_NovaQuickProfile = kQuickProfileGuid;
const GUID GUID_NovaDisplayAttributeInput = {
    0x098237a7, 0x192c, 0x4df7, {0xb5, 0xe2, 0x7a, 0xcd, 0x84, 0x4e, 0x20, 0xa9}};
const GUID GUID_NovaDisplayAttributeTarget = {
    0xc9896b24, 0x7b46, 0x40fc, {0xa3, 0xf7, 0xc1, 0x40, 0xe9, 0xa7, 0x1d, 0xac}};
const GUID GUID_NovaDisplayAttributeError = {
    0xf020e123, 0x2d67, 0x49b0, {0x98, 0x73, 0x74, 0x96, 0x9a, 0xee, 0x71, 0x01}};
const GUID GUID_NovaDisplayAttributeCode = {
    0x9e3c4a5d, 0x24fa, 0x4e8a, {0x96, 0x16, 0x7f, 0xe0, 0x25, 0xb2, 0x9c, 0xb6}};
const GUID GUID_NovaPreservedKeyFullShape = {
    0xdee969e4, 0x5b3e, 0x43ad, {0xa1, 0x07, 0xcb, 0x36, 0xff, 0x74, 0x6d, 0xcf}};
const GUID GUID_NovaCandidateUIElement = {
    0x1928d036, 0xb557, 0x46a4, {0x8c, 0x80, 0xd9, 0xe4, 0x72, 0x90, 0x12, 0x52}};

std::wstring ModuleDirectory() {
    wchar_t path[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(g_hInstance, path, ARRAYSIZE(path));
    if (n == 0 || n >= ARRAYSIZE(path)) {
        return {};
    }
    std::wstring dir(path, n);
    size_t slash = dir.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring() : dir.substr(0, slash + 1);
}

std::wstring FindInstalledFile(const wchar_t* name) {
    std::wstring dir = ModuleDirectory();
    if (dir.empty()) {
        return {};
    }
    std::wstring candidate = dir + name;
    if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return candidate;
    }
    // One level up: <install>\x86\NovaChangJie.dll -> <install>\name
    size_t slash = dir.find_last_of(L'\\', dir.size() - 2);
    if (slash != std::wstring::npos) {
        candidate = dir.substr(0, slash + 1) + name;
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return candidate;
        }
    }
    return {};
}

void LaunchSettings(HWND owner, const wchar_t* args) {
    std::wstring exe = FindInstalledFile(L"ui\\NovaChangJieSettingsUI.exe");
    if (exe.empty()) {
        return;
    }
    ShellExecuteW(owner, L"open", exe.c_str(), args, nullptr, SW_SHOWNORMAL);
}

}  // namespace nova
