#pragma once

#include <windows.h>

namespace fasticc {

int ShowCenteredMessageBox(HWND owner, LPCWSTR text, LPCWSTR caption, UINT type);

}  // namespace fasticc
