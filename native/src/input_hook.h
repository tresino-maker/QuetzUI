#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace input_hook {

using WndProcCallback = int (*)(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, int* out_swallow);

bool Install(HWND hwnd);
void Uninstall();
bool IsInstalled();
HWND GetHwnd();

void SetCallback(WndProcCallback cb);

bool WantCaptureMouse();
bool WantCaptureKeyboard();
void UpdateCaptureFlags(bool ui_visible, bool want_mouse, bool want_keyboard);

} // namespace input_hook
