#include "input_hook.h"
#include "logger.h"

#include <atomic>

namespace input_hook {

namespace {
HWND g_hwnd = nullptr;
WNDPROC g_orig_wndproc = nullptr;
bool g_is_unicode = false;
std::atomic<WndProcCallback> g_callback{ nullptr };
std::atomic<bool> g_want_mouse{ false };
std::atomic<bool> g_want_keyboard{ false };
std::atomic<bool> g_ui_visible{ false };
std::atomic<int> g_active_cb{ 0 };

bool IsMouseInputMsg(UINT msg) {
    return (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
           msg == WM_MOUSEHOVER || msg == WM_MOUSELEAVE;
}

bool IsKeyboardInputMsg(UINT msg) {
    return msg == WM_KEYDOWN || msg == WM_KEYUP ||
           msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP ||
           msg == WM_CHAR || msg == WM_SYSCHAR;
}

LRESULT CALLBACK QuetzWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WndProcCallback cb = g_callback.load(std::memory_order_acquire);
    if (cb && g_ui_visible.load(std::memory_order_relaxed)) {
        g_active_cb.fetch_add(1, std::memory_order_acq_rel);
        // Re-check after increment so SetCallback(nullptr) can safely drain before FreeLibrary.
        cb = g_callback.load(std::memory_order_acquire);
        if (cb) {
            int swallow = 0;
            int handled = cb(hWnd, msg, wParam, lParam, &swallow);
            g_active_cb.fetch_sub(1, std::memory_order_acq_rel);
            if (handled && swallow) {
                return 0;
            }
            if (g_want_mouse.load(std::memory_order_relaxed) && IsMouseInputMsg(msg)) {
                return 0;
            }
            if (g_want_keyboard.load(std::memory_order_relaxed) && IsKeyboardInputMsg(msg)) {
                return 0;
            }
        } else {
            g_active_cb.fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    if (g_orig_wndproc) {
        return g_is_unicode
                   ? CallWindowProcW(g_orig_wndproc, hWnd, msg, wParam, lParam)
                   : CallWindowProcA(g_orig_wndproc, hWnd, msg, wParam, lParam);
    }
    return g_is_unicode
               ? DefWindowProcW(hWnd, msg, wParam, lParam)
               : DefWindowProcA(hWnd, msg, wParam, lParam);
}

} // namespace

void SetCallback(WndProcCallback cb) {
    g_callback.store(cb, std::memory_order_release);
    if (!cb) {
        // Wait briefly for any active WndProc callback invocation to return before FreeLibrary.
        for (int i = 0; i < 200 && g_active_cb.load(std::memory_order_acquire) > 0; ++i) {
            Sleep(1);
        }
    }
}

bool Install(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    if (g_orig_wndproc && g_hwnd == hwnd) return true;
    Uninstall();
    g_hwnd = hwnd;
    g_is_unicode = (IsWindowUnicode(hwnd) != FALSE);
    SetLastError(0);
    LONG_PTR prev = g_is_unicode
                        ? SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuetzWndProc))
                        : SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(QuetzWndProc));
    if (prev == 0 && GetLastError() != 0) {
        qlog::Write("WARNING: SetWindowLongPtr failed (unicode=%d err=%lu)", g_is_unicode ? 1 : 0, GetLastError());
        g_hwnd = nullptr;
        return false;
    }
    g_orig_wndproc = reinterpret_cast<WNDPROC>(prev);
    qlog::Write("WndProc subclass installed on HWND=0x%p (unicode=%d prev=0x%p)",
                hwnd, g_is_unicode ? 1 : 0, g_orig_wndproc);
    return true;
}

void Uninstall() {
    SetCallback(nullptr);
    g_want_mouse.store(false, std::memory_order_relaxed);
    g_want_keyboard.store(false, std::memory_order_relaxed);
    g_ui_visible.store(false, std::memory_order_relaxed);
    if (g_hwnd && g_orig_wndproc && IsWindow(g_hwnd)) {
        LONG_PTR cur = g_is_unicode
                           ? GetWindowLongPtrW(g_hwnd, GWLP_WNDPROC)
                           : GetWindowLongPtrA(g_hwnd, GWLP_WNDPROC);
        if (cur == reinterpret_cast<LONG_PTR>(QuetzWndProc)) {
            if (g_is_unicode) {
                SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_orig_wndproc));
            } else {
                SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_orig_wndproc));
            }
            qlog::Write("WndProc restored on HWND=0x%p", g_hwnd);
        } else {
            qlog::Write("WARNING: WndProc changed externally before restore (cur=0x%p)", reinterpret_cast<void*>(cur));
        }
    }
    g_orig_wndproc = nullptr;
    g_hwnd = nullptr;
    g_is_unicode = false;
}

bool IsInstalled() {
    return g_orig_wndproc != nullptr;
}

HWND GetHwnd() {
    return g_hwnd;
}

bool WantCaptureMouse() {
    return g_ui_visible.load(std::memory_order_relaxed) && g_want_mouse.load(std::memory_order_relaxed);
}

bool WantCaptureKeyboard() {
    return g_ui_visible.load(std::memory_order_relaxed) && g_want_keyboard.load(std::memory_order_relaxed);
}

void UpdateCaptureFlags(bool ui_visible, bool want_mouse, bool want_keyboard) {
    g_ui_visible.store(ui_visible, std::memory_order_relaxed);
    g_want_mouse.store(want_mouse, std::memory_order_relaxed);
    g_want_keyboard.store(want_keyboard, std::memory_order_relaxed);
}

} // namespace input_hook
