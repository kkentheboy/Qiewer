#pragma once

#include <windows.h>

namespace fasticc {

// Displays the modal Layer 1 universal welcome dialog (840 x 520 DIP, 5 slides).
// Returns true if the dialog opened and closed cleanly.
bool ShowOnboardingWelcomeDialog(HWND owner, HINSTANCE instance);

}  // namespace fasticc
