#pragma once
#include <string>
#include <windows.h>

namespace player {

// Runs the MCRAW player window until it is closed. Used when the app is started with a clip.
int run(HINSTANCE instance, const std::wstring& path);

// Opens a clip in a separate player window.
bool launch(const std::wstring& path);

} // namespace player
