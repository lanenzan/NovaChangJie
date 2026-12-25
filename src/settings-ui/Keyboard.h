// NovaChangJie settings - the user's keyboard list, for the installer.
#pragma once

#include <string>
#include <vector>

namespace NovaUi {

// Adds both input methods to the user's keyboard list, or removes them.
// `langs` are language IDs such as "0404"; empty means the defaults. Returns
// the process exit code (0: done).
int ManageKeyboard(bool add, std::vector<std::wstring> langs);

}  // namespace NovaUi
