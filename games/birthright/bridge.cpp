// Present the native Windows engine's DIB through Direct3D 12.
#include <windows.h>
#include <windowsx.h>
#include <bcrypt.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <map>
#include <mutex>
#include <share.h>
#include <vector>
#include "runtime/presenter.h"
#include "framebuffer.h"
#include "input.h"

namespace {
std::atomic<HWND> game_window{nullptr};
HWND render_window = nullptr;
WNDPROC original_proc = nullptr;
std::unique_ptr<nax::Presenter> presenter;
std::vector<uint32_t> pixels;
UINT frame_width = 0, frame_height = 0;
bool failed = false, fullscreen = false, drawing = false;
bool fullscreen_repair_pending = false;
bool capture = false;
bool dirty = false;
constexpr UINT fit_window_message = WM_APP + 0x4e4;
constexpr UINT repair_fullscreen_message = WM_APP + 0x4e5;
constexpr UINT render_message = WM_APP + 0x4e6;
constexpr UINT start_fullscreen_message = WM_APP + 0x4e7;
HANDLE render_timer = nullptr;

std::filesystem::path runtime_dir() {
    wchar_t filename[32768];
    const DWORD length = GetModuleFileNameW(nullptr, filename, 32768);
    if (!length || length >= 32768) return std::filesystem::current_path();
    return std::filesystem::path(filename).parent_path();
}

std::filesystem::path picture_settings_path() {
    return runtime_dir() / L"nax-picture.ini";
}
std::atomic<bool> render_pending{false};
int filter = 0;
WINDOWPLACEMENT placement{sizeof(placement)};
LONG window_style = 0;
DWORD render_thread = 0;
uint64_t frames = 0;
ULONGLONG last_present = 0;
FILE* log_file = nullptr;
std::map<HBITMAP, LONG> bitmap_heights;
std::mutex bitmap_mutex;
thread_local birthright::CursorEcho cursor_echo;
thread_local birthright::PendingPress pending_press;
thread_local int sampled_press = 0;
std::mutex log_mutex;
bool engine_verified = false;
bool trace_input = false;
int trace_samples = 0;
void log(const char* format, ...);

bool verify_engine() {
    wchar_t filename[32768];
    const DWORD length = GetModuleFileNameW(nullptr, filename, 32768);
    if (!length || length >= 32768) return false;
    std::ifstream file(std::filesystem::path(filename), std::ios::binary | std::ios::ate);
    if (!file) return false;
    const auto size = file.tellg();
    if (size <= 0 || size > 16 * 1024 * 1024) return false;
    std::vector<uint8_t> data(static_cast<size_t>(size));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(data.data()), size)) return false;
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    DWORD object_size = 0, returned = 0;
    bool ok = BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size),
                                sizeof(object_size), &returned, 0) >= 0;
    std::vector<uint8_t> object(object_size);
    uint8_t digest[32]{};
    if (ok) ok = BCryptCreateHash(algorithm, &hash, object.data(), object_size, nullptr, 0, 0) >= 0;
    if (ok) ok = BCryptHashData(hash, data.data(), ULONG(data.size()), 0) >= 0;
    if (ok) ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return false;
    char actual[65]{};
    for (int i = 0; i < 32; ++i) std::snprintf(actual + i * 2, 3, "%02x", unsigned(digest[i]));
    return strcmp(actual, "1a48a67324f64dc604be0ed7d94d9bdbd437b6ea7345e258fd3ee59a84ea2066") == 0;
}

void sync_mouse_position(HWND hwnd, POINT point) {
    if (!engine_verified) return;
    RECT client{};
    if (!GetClientRect(hwnd, &client)) return;
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    // Verified 1.4.2.45810 mouse sampling routine: logical size globals and the
    // two coordinate stores preceding its button poll. The full linked file is
    // SHA-256 checked before any of these addresses can be used.
    const LONG logical_width = *reinterpret_cast<volatile LONG*>(base + 0x17a458);
    const LONG logical_height = *reinterpret_cast<volatile LONG*>(base + 0x17a45c);
    const LONG x = birthright::logical_coordinate(point.x, client.right, logical_width);
    const LONG y = birthright::logical_coordinate(point.y, client.bottom, logical_height);
    InterlockedExchange(reinterpret_cast<volatile LONG*>(base + 0x1ad620), x);
    InterlockedExchange(reinterpret_cast<volatile LONG*>(base + 0x1ad624), y);
    if (trace_input && trace_samples > 0)
        log("Mouse sync client %ld,%ld logical %ld,%ld size %ld,%ld client size %ld,%ld", point.x, point.y,
            x, y, logical_width, logical_height, client.right, client.bottom);
}

BOOL WINAPI engine_get_cursor_pos(POINT* point) {
    const BOOL result = GetCursorPos(point);
    if (result && point) cursor_echo.record(point->x, point->y);
    return result;
}

BOOL WINAPI engine_set_cursor_pos(int x, int y) {
    // The engine writes each sampled cursor position straight back to Windows.
    // That redundant write can undo a real movement arriving between the calls.
    if (cursor_echo.consume(x, y)) return TRUE;
    return SetCursorPos(x, y);
}

void map_mouse(POINT* point) {
    const HWND hwnd = game_window.load();
    if (!hwnd) return;
    RECT client{};
    if (!GetClientRect(hwnd, &client)) return;
    const RECT picture = nax::Presenter::picture_rect(hwnd, frame_width, frame_height);
    point->x = birthright::map_coordinate(point->x, picture.left, picture.right - picture.left, client.right);
    point->y = birthright::map_coordinate(point->y, picture.top, picture.bottom - picture.top, client.bottom);
}

BOOL WINAPI engine_screen_to_client(HWND hwnd, POINT* point) {
    const BOOL result = ScreenToClient(hwnd, point);
    if (result && hwnd == game_window && point) {
        map_mouse(point);
        const auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
        if (reinterpret_cast<uint8_t*>(_ReturnAddress()) == base + 0x22377) {
            // This verified call immediately precedes the engine clearing its
            // mouse flag and polling physical buttons. A released quick click
            // would otherwise disappear before the UI can inspect it.
            const auto press = pending_press.sample(*reinterpret_cast<volatile LONG*>(base + 0x1ad628));
            sampled_press = press.button;
            if (press.button) {
                point->x = press.x;
                point->y = press.y;
                if (trace_input) log("Preserved pending mouse press %d at %d,%d", press.button, press.x, press.y);
            }
        }
        if (trace_input && trace_samples > 0) {
            --trace_samples;
            log("Mouse poll client %ld,%ld", point->x, point->y);
        }
    }
    return result;
}

SHORT WINAPI engine_get_async_key_state(int key) {
    const SHORT physical = GetAsyncKeyState(key);
    const auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto caller = reinterpret_cast<uint8_t*>(_ReturnAddress());
    const bool right = key == VK_RBUTTON && caller == base + 0x223b9;
    const bool left = key == VK_LBUTTON && caller == base + 0x223d8;
    if ((right && sampled_press == 2) || (left && sampled_press == 1)) {
        sampled_press = 0;
        return SHORT(physical | 0x8000);
    }
    if (left || (right && (physical & 0x8000))) sampled_press = 0;
    return physical;
}

DWORD WINAPI engine_get_tick_count() {
    const auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto caller = reinterpret_cast<uint8_t*>(_ReturnAddress());
    // The verified frame pacer repeatedly calls the stackless tick function
    // at 0x23b80 from 0x12ed until the next 55 ms tick. Its return address is
    // immediately above that function's GetTickCount return slot. Yield only
    // in this wait and the explicit delay loop, keeping the real deadlines.
    const bool frame_wait = caller == base + 0x23b86 &&
        reinterpret_cast<uint8_t**>(_AddressOfReturnAddress())[1] == base + 0x12f2;
    if (frame_wait || caller == base + 0x23bac) Sleep(1);
    return GetTickCount();
}

BOOL WINAPI engine_peek_message(MSG* message, HWND hwnd, UINT first, UINT last, UINT remove) {
    const BOOL result = PeekMessageA(message, hwnd, first, last, remove);
    const auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const HWND game = game_window.load();
    // The inactive WinMain loop otherwise spins after its idle handler returns.
    // Wake for input or our render timer; active and filtered polls stay native.
    if (!result && game && !hwnd && !first && !last && (remove & PM_REMOVE) &&
        reinterpret_cast<uint8_t*>(_ReturnAddress()) == base + 0x21905 && GetForegroundWindow() != game)
        MsgWaitForMultipleObjectsEx(0, nullptr, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    return result;
}

bool hook_import(const char* name, ULONG_PTR replacement, const char* library = "USER32.DLL") {
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    const auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    auto imports = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress);
    for (; imports->Name; ++imports) {
        if (_stricmp(reinterpret_cast<const char*>(base + imports->Name), library) != 0) continue;
        if (!imports->OriginalFirstThunk) return false;
        auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imports->OriginalFirstThunk);
        auto functions = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imports->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++functions) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto symbol = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(symbol->Name), name) != 0) continue;
            DWORD protection = 0;
            if (!VirtualProtect(&functions->u1.Function, sizeof(ULONG_PTR), PAGE_READWRITE, &protection)) return false;
            functions->u1.Function = replacement;
            DWORD unused;
            VirtualProtect(&functions->u1.Function, sizeof(ULONG_PTR), protection, &unused);
            return true;
        }
    }
    return false;
}

void log(const char* format, ...) {
    std::lock_guard<std::mutex> lock(log_mutex);
    if (!log_file) {
        const auto log_path = runtime_dir() / L"nax-dx12.log";
        log_file = _wfsopen(log_path.c_str(), L"w", _SH_DENYNO);
    }
    if (!log_file) return;
    va_list args;
    va_start(args, format);
    vfprintf(log_file, format, args);
    va_end(args);
    fputc('\n', log_file);
    fflush(log_file);
}

RECT fit_window(RECT rectangle, const RECT& work) {
    const int width = rectangle.right - rectangle.left;
    const int height = rectangle.bottom - rectangle.top;
    const int available_width = work.right - work.left;
    const int available_height = work.bottom - work.top;
    if (width <= 0 || height <= 0 || available_width <= 0 || available_height <= 0) return rectangle;
    const double scale = std::min({1.0, double(available_width) / width, double(available_height) / height});
    const int fitted_width = std::max(1, int(width * scale));
    const int fitted_height = std::max(1, int(height * scale));
    rectangle.left = std::clamp(rectangle.left, work.left, work.right - fitted_width);
    rectangle.top = std::clamp(rectangle.top, work.top, work.bottom - fitted_height);
    rectangle.right = rectangle.left + fitted_width;
    rectangle.bottom = rectangle.top + fitted_height;
    return rectangle;
}

void constrain_window_position(HWND hwnd, WINDOWPOS* position) {
    if (!position || fullscreen || (position->flags & SWP_NOSIZE)) return;
    RECT current{}; GetWindowRect(hwnd, &current);
    const int x = position->flags & SWP_NOMOVE ? current.left : position->x;
    const int y = position->flags & SWP_NOMOVE ? current.top : position->y;
    RECT requested{x, y, x + position->cx, y + position->cy};
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const RECT target = fit_window(requested, monitor.rcWork);
    position->x = target.left; position->y = target.top;
    position->cx = target.right - target.left; position->cy = target.bottom - target.top;
    position->flags &= ~SWP_NOMOVE;
}

void repair_fullscreen(HWND hwnd) {
    if (!fullscreen) return;
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    RECT current{}; GetWindowRect(hwnd, &current);
    const auto& target = monitor.rcMonitor;
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    if (EqualRect(&current, &target) && !(style & WS_OVERLAPPEDWINDOW)) return;
    // Let the native resolution operation finish before restoring fullscreen.
    // Its buffer setup depends on observing the size it requested synchronously.
    placement.rcNormalPosition = fit_window(current, monitor.rcWork);
    SetWindowLongW(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
    SetWindowPos(hwnd, HWND_TOP, target.left, target.top, target.right - target.left,
                 target.bottom - target.top, SWP_FRAMECHANGED);
    log("Restored fullscreen after native resolution change");
}

void toggle_fullscreen() {
    if (!fullscreen) {
        window_style = GetWindowLongW(game_window, GWL_STYLE);
        GetWindowPlacement(game_window, &placement);
        MONITORINFO monitor{sizeof(monitor)};
        GetMonitorInfoW(MonitorFromWindow(game_window, MONITOR_DEFAULTTONEAREST), &monitor);
        SetWindowLongW(game_window, GWL_STYLE, window_style & ~WS_OVERLAPPEDWINDOW);
        fullscreen = true;
        SetWindowPos(game_window, HWND_TOP, monitor.rcMonitor.left, monitor.rcMonitor.top,
                     monitor.rcMonitor.right - monitor.rcMonitor.left,
                     monitor.rcMonitor.bottom - monitor.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        fullscreen = false;
        SetWindowLongW(game_window, GWL_STYLE, window_style);
        SetWindowPlacement(game_window, &placement);
        SetWindowPos(game_window, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
}

void present_frame() {
    if (!presenter || drawing || IsIconic(game_window)) return;
    // Refresh idle composition occasionally as well as on game updates.
    if (!dirty && !capture && GetTickCount64() - last_present < 250) return;
    drawing = true;
    std::filesystem::path path;
    if (capture) {
        SYSTEMTIME time;
        GetLocalTime(&time);
        wchar_t name[100];
        swprintf_s(name, L"Birthright-%04u%02u%02u-%02u%02u%02u-%03u.png", time.wYear,
                   time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
        path = runtime_dir() / name;
    }
    presenter->draw(pixels.data(), filter, capture ? &path : nullptr);
    drawing = false;
    capture = false;
    dirty = false;
    last_present = GetTickCount64();
    ++frames;
    if (trace_input && (frames == 1 || frames % 120 == 0))
        log("Render clock %llu; frames %llu; minimized %d; foreground %d; center %08x; present %08lx; style %08lx; exstyle %08lx",
            GetTickCount64(), frames, int(IsIconic(game_window)), int(GetForegroundWindow() == game_window),
            pixels.empty() ? 0u : pixels[pixels.size() / 2], presenter->last_present_result(),
            GetWindowLongW(game_window, GWL_STYLE), GetWindowLongW(game_window, GWL_EXSTYLE));
    if (frames == 1 || frames % 600 == 0) log("Presented %llu DX12 frames", static_cast<unsigned long long>(frames));
}

LRESULT CALLBACK render_window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{}; BeginPaint(hwnd, &paint); EndPaint(hwnd, &paint);
        dirty = true;
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool create_render_window(HWND parent) {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = render_window_proc;
    type.hInstance = instance;
    type.lpszClassName = L"NaxBirthrightDX12Picture";
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    RECT client{}; GetClientRect(parent, &client);
    // A flip-model swap chain must have its own HWND. The legacy engine still
    // uses GDI and palette operations on its original window; mixing both APIs
    // on that same HWND can clear an otherwise valid DX12 presentation.
    render_window = CreateWindowExW(WS_EX_NOACTIVATE, type.lpszClassName, L"",
        WS_CHILD | WS_VISIBLE, 0, 0, client.right, client.bottom, parent, nullptr, instance, nullptr);
    if (!render_window) return false;
    SetWindowLongW(parent, GWL_STYLE, GetWindowLongW(parent, GWL_STYLE) | WS_CLIPCHILDREN);
    return true;
}

VOID CALLBACK render_tick(PVOID, BOOLEAN) {
    const HWND hwnd = game_window.load();
    if (hwnd && !render_pending.exchange(true)) {
        if (!PostMessageW(hwnd, render_message, 0, 0)) render_pending = false;
    }
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_STYLECHANGING && wparam == GWL_STYLE && render_window)
        reinterpret_cast<STYLESTRUCT*>(lparam)->styleNew |= WS_CLIPCHILDREN;
    if (message == WM_ERASEBKGND && presenter) return 1;
    if (message == WM_ACTIVATE || message == WM_ACTIVATEAPP || message == WM_SHOWWINDOW)
        dirty = true;
    if (message == WM_WINDOWPOSCHANGING)
        constrain_window_position(hwnd, reinterpret_cast<WINDOWPOS*>(lparam));
    if ((message == WM_WINDOWPOSCHANGED || message == WM_STYLECHANGED || message == WM_DISPLAYCHANGE) &&
        fullscreen && !fullscreen_repair_pending) {
        fullscreen_repair_pending = true;
        PostMessageW(hwnd, repair_fullscreen_message, 0, 0);
    }
    if (message == repair_fullscreen_message) {
        // Keep this true through our own style/position notifications.
        repair_fullscreen(hwnd);
        fullscreen_repair_pending = false;
        return 0;
    }
    if (message == fit_window_message) {
        RECT rectangle{}; GetWindowRect(hwnd, &rectangle);
        SetWindowPos(hwnd, nullptr, rectangle.left, rectangle.top,
                     rectangle.right - rectangle.left, rectangle.bottom - rectangle.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    if (message == render_message) {
        render_pending = false;
        present_frame();
        return 0;
    }
    if (message == start_fullscreen_message) {
        if (!fullscreen) toggle_fullscreen();
        return 0;
    }
    if (message == WM_SYSKEYDOWN && wparam == VK_RETURN) {
        if (!(lparam & (1u << 30))) toggle_fullscreen();
        return 0;
    }
    if (message == WM_KEYDOWN && wparam == VK_F11) {
        if (!(lparam & (1u << 30))) {
            filter = (filter + 1) % nax::Presenter::kFilterCount;
            wchar_t value[12];
            swprintf_s(value, L"%d", filter);
            const auto settings_file = picture_settings_path();
            WritePrivateProfileStringW(L"Picture", L"Filter", value, settings_file.c_str());
            dirty = true;
            log("Filter %d", filter);
        }
        return 0;
    }
    if (message == WM_KEYDOWN && wparam == VK_F12) {
        capture = true;
        return 0;
    }
    if (message == WM_SIZE && presenter && wparam != SIZE_MINIMIZED && !drawing) {
        RECT client{}; GetClientRect(hwnd, &client);
        SetWindowPos(render_window, nullptr, 0, 0, client.right, client.bottom,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        presenter->resize(); dirty = true;
    }
    if (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST &&
        message != WM_MOUSEWHEEL && message != WM_MOUSEHWHEEL) {
        if (trace_input && (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN)) {
            trace_samples = 6;
            log("Mouse message %u raw %d,%d", message, GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
        }
        POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        map_mouse(&point);
        sync_mouse_position(hwnd, point);
        if (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN)
            pending_press.record(message == WM_LBUTTONDOWN ? 1 : 2, point.x, point.y);
        lparam = MAKELPARAM(point.x, point.y);
    }
    // The engine's existing resolution settings already map display coordinates
    // to its logical picture. Preserve that mapping, including wheel messages.
    if (message == WM_NCDESTROY) {
        auto previous = original_proc;
        game_window = nullptr;
        if (render_timer) DeleteTimerQueueTimer(nullptr, render_timer, INVALID_HANDLE_VALUE);
        render_timer = nullptr;
        presenter.reset();
        render_window = nullptr;
        log("Window closed after %llu DX12 frames", static_cast<unsigned long long>(frames));
        return CallWindowProcA(previous, hwnd, message, wparam, lparam);
    }
    const LRESULT result = CallWindowProcA(original_proc, hwnd, message, wparam, lparam);
    if (message == WM_PAINT) dirty = true;
    if (trace_input && (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN)) {
        auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
        log("Mouse native after handler %ld,%ld buttons %ld", *reinterpret_cast<LONG*>(base + 0x1ad620),
            *reinterpret_cast<LONG*>(base + 0x1ad624), *reinterpret_cast<LONG*>(base + 0x1ad628));
    }
    return result;
}

bool bind(HWND hwnd, UINT width, UINT height) {
    if (GetCurrentThreadId() != GetWindowThreadProcessId(hwnd, nullptr)) return false;
    if (game_window && hwnd != game_window) return false;
    if (!game_window) {
        if (!verify_engine()) {
            failed = true;
            MessageBoxA(hwnd, "The DirectX 12 bridge requires the supported Preservation Patch 1.4.2.45810 engine. Rebuild the Birthright target.",
                        "Birthright", MB_OK | MB_ICONERROR);
            return false;
        }
        engine_verified = true;
        char trace_value[8]{};
        GetEnvironmentVariableA("NAX_BIRTHRIGHT_TRACE_INPUT", trace_value, sizeof(trace_value));
        trace_input = trace_value[0] == '1';
        game_window = hwnd;
        render_thread = GetCurrentThreadId();
        original_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(hwnd, GWLP_WNDPROC,
                                                    reinterpret_cast<LONG_PTR>(window_proc)));
        if (!original_proc) { game_window = nullptr; return false; }
        if (!hook_import("ScreenToClient", reinterpret_cast<ULONG_PTR>(engine_screen_to_client)) ||
            !hook_import("GetCursorPos", reinterpret_cast<ULONG_PTR>(engine_get_cursor_pos)) ||
            !hook_import("SetCursorPos", reinterpret_cast<ULONG_PTR>(engine_set_cursor_pos)) ||
            !hook_import("GetAsyncKeyState", reinterpret_cast<ULONG_PTR>(engine_get_async_key_state)) ||
            !hook_import("PeekMessageA", reinterpret_cast<ULONG_PTR>(engine_peek_message)) ||
            !hook_import("GetTickCount", reinterpret_cast<ULONG_PTR>(engine_get_tick_count), "KERNEL32.DLL")) {
            log("Could not attach native engine hooks");
            SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_proc));
            game_window = nullptr;
            failed = true;
            return false;
        }
        if (!CreateTimerQueueTimer(&render_timer, nullptr, render_tick, nullptr, 16, 16, WT_EXECUTEDEFAULT)) {
            SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_proc));
            game_window = nullptr;
            failed = true;
            return false;
        }
        PostMessageW(hwnd, fit_window_message, 0, 0);
        char value[32]{};
        const auto settings_file = picture_settings_path();
        filter = std::clamp(int(GetPrivateProfileIntW(L"Picture", L"Filter", 0, settings_file.c_str())),
                            0, nax::Presenter::kFilterCount - 1);
        GetEnvironmentVariableA("NAX_BIRTHRIGHT_FILTER", value, sizeof(value));
        if (strcmp(value, "sharp") == 0) filter = 0;
        if (strcmp(value, "smooth") == 0) filter = 1;
        if (strcmp(value, "crt") == 0) filter = 2;
        if (strcmp(value, "clarity") == 0) filter = 3;
        GetEnvironmentVariableA("NAX_BIRTHRIGHT_FULLSCREEN", value, sizeof(value));
        if (strcmp(value, "1") == 0) PostMessageW(hwnd, start_fullscreen_message, 0, 0);
        log("Native Birthright GDI bridge; Direct3D 12; PID %lu", GetCurrentProcessId());
    }
    if (GetCurrentThreadId() != render_thread) return false;
    if (!presenter || frame_width != width || frame_height != height) {
        presenter.reset();
        auto next = std::make_unique<nax::Presenter>();
        std::string error;
        if (!render_window && !create_render_window(hwnd))
            error = "Creating the DirectX 12 picture window failed.";
        if (!error.empty() || !next->init(render_window, &error, width, height)) {
            log("DX12 initialization failed: %s", error.c_str());
            failed = true;
            game_window = nullptr;
            if (render_timer) DeleteTimerQueueTimer(nullptr, render_timer, INVALID_HANDLE_VALUE);
            render_timer = nullptr;
            if (render_window) DestroyWindow(render_window);
            render_window = nullptr;
            SetWindowLongPtrA(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_proc));
            MessageBoxA(hwnd, error.c_str(), "Birthright DirectX 12", MB_OK | MB_ICONERROR);
            return false;
        }
        frame_width = width;
        frame_height = height;
        presenter = std::move(next);
        pixels.assign(size_t(width) * height, 0xff000000u);
        log("DX12 picture %ux%u", width, height);
    }
    return true;
}
} // namespace

extern "C" HBITMAP WINAPI NaxCreateDIBSection(HDC dc, const BITMAPINFO* info, UINT usage,
                                              void** bits, HANDLE section, DWORD offset) {
    HBITMAP result = CreateDIBSection(dc, info, usage, bits, section, offset);
    if (result && info) {
        std::lock_guard<std::mutex> lock(bitmap_mutex);
        bitmap_heights[result] = info->bmiHeader.biHeight;
    }
    return result;
}

extern "C" BOOL WINAPI NaxDeleteObject(HGDIOBJ object) {
    const BOOL result = DeleteObject(object);
    if (result) {
        std::lock_guard<std::mutex> lock(bitmap_mutex);
        bitmap_heights.erase(reinterpret_cast<HBITMAP>(object));
    }
    return result;
}

extern "C" BOOL WINAPI NaxStretchBlt(HDC destination, int x, int y, int width, int height,
                                    HDC source, int sx, int sy, int sw, int sh, DWORD operation) {
    // Internal DIB copies and non-game windows keep their original GDI behavior.
    HWND hwnd = WindowFromDC(destination);
    if (failed || drawing || !hwnd || GetAncestor(hwnd, GA_ROOT) != hwnd || operation != SRCCOPY)
        return StretchBlt(destination, x, y, width, height, source, sx, sy, sw, sh, operation);
    DIBSECTION dib{};
    auto bitmap = static_cast<HBITMAP>(GetCurrentObject(source, OBJ_BITMAP));
    if (GetObjectW(bitmap, sizeof(dib), &dib) != sizeof(dib) || !dib.dsBm.bmBits ||
        dib.dsBm.bmBitsPixel != 8 || dib.dsBm.bmPlanes != 1 ||
        dib.dsBm.bmWidth < 1 || dib.dsBm.bmWidth > 8192 ||
        dib.dsBm.bmHeight < 1 || dib.dsBm.bmHeight > 8192)
        return StretchBlt(destination, x, y, width, height, source, sx, sy, sw, sh, operation);
    LONG original_height = 0;
    {
        std::lock_guard<std::mutex> lock(bitmap_mutex);
        const auto found = bitmap_heights.find(bitmap);
        if (found != bitmap_heights.end()) original_height = found->second;
    }
    if (!original_height)
        return StretchBlt(destination, x, y, width, height, source, sx, sy, sw, sh, operation);
    RECT client{};
    if (!GetClientRect(hwnd, &client) || client.right < 1 || client.bottom < 1 ||
        client.right > 8192 || client.bottom > 8192 || sw <= 0 || sh <= 0 || width <= 0 || height <= 0)
        return StretchBlt(destination, x, y, width, height, source, sx, sy, sw, sh, operation);
    UINT picture_width = frame_width ? frame_width : UINT(dib.dsBm.bmWidth);
    UINT picture_height = frame_height ? frame_height : UINT(dib.dsBm.bmHeight);
    if (x == 0 && y == 0 && width == client.right && height == client.bottom &&
        sx == 0 && sy == 0 && sw <= dib.dsBm.bmWidth && sh <= dib.dsBm.bmHeight) {
        picture_width = UINT(sw);
        picture_height = UINT(sh);
    }
    if (!bind(hwnd, picture_width, picture_height))
        return StretchBlt(destination, x, y, width, height, source, sx, sy, sw, sh, operation);
    if (frames == 0) {
        SIZE window{}, viewport{};
        GetWindowExtEx(source, &window);
        GetViewportExtEx(source, &viewport);
        log("DIB height %ld (requested %ld); source %d,%d %dx%d; destination %d,%d %dx%d; map %d ext %ld,%ld -> %ld,%ld",
            dib.dsBmih.biHeight, original_height, sx, sy, sw, sh, x, y, width, height, GetMapMode(source),
            window.cx, window.cy, viewport.cx, viewport.cy);
    }
    // Flush the calling thread's GDI batch before reading the DIB's shared memory.
    GdiFlush();
    RGBQUAD palette[256]{};
    if (GetDIBColorTable(source, 0, 256, palette) != 256)
        return StretchBlt(destination, x, y, width, height, source, sx, sy, sw, sh, operation);
    uint32_t colors[256];
    for (int i = 0; i < 256; ++i)
        colors[i] = palette[i].rgbRed | (uint32_t(palette[i].rgbGreen) << 8) |
                    (uint32_t(palette[i].rgbBlue) << 16) | 0xff000000u;
    // Dialogs and cursor sprites temporarily change a region of the source DIB,
    // blit it, then restore the source. Preserve the destination between calls.
    const auto target = birthright::scale_rect({x, y, width, height}, client.right, client.bottom,
                                              int(frame_width), int(frame_height));
    birthright::blit(pixels.data(), int(frame_width), int(frame_height),
        static_cast<const uint8_t*>(dib.dsBm.bmBits), dib.dsBm.bmWidth, dib.dsBm.bmHeight,
        dib.dsBm.bmWidthBytes, original_height < 0, colors, {sx, sy, sw, sh}, target);
    // Coalesce the engine's partial GDI updates into display frames. Waiting for
    // vertical sync on each small blit would slow its simulation and input loop.
    dirty = true;
    if (frames == 0) present_frame();
    return TRUE;
}
