// Launch the owner's patched native engine with its private data directory.
#include <windows.h>
#include <shellapi.h>
#include <filesystem>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    wchar_t module[32768];
    if (!GetModuleFileNameW(nullptr, module, 32768)) return 1;
    const auto directory = std::filesystem::path(module).parent_path();
    auto data = (directory / L".." / L".." / L"gamedata" / L"birthright").lexically_normal();
    if (std::filesystem::is_regular_file(directory / L"game" / L"BRSETUP.CFG"))
        data = directory / L"game";
    wchar_t configured[32768];
    const auto settings = directory / L"Birthright.ini";
    if (GetPrivateProfileStringW(L"Game", L"Data", L"", configured, 32768, settings.c_str())) {
        const std::filesystem::path cfg_path(configured);
        data = cfg_path.is_relative() ? (directory / cfg_path).lexically_normal() : cfg_path;
    }
    int count = 0;
    auto arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    std::wstring filter;
    bool fullscreen = false;
    bool valid = arguments != nullptr;
    for (int i = 1; valid && i < count; ++i) {
        const std::wstring option = arguments[i];
        if (option == L"--data" && i + 1 < count) data = std::filesystem::absolute(arguments[++i]);
        else if (option == L"--filter" && i + 1 < count) filter = arguments[++i];
        else if (option == L"--fullscreen") fullscreen = true;
        else valid = false;
    }
    if (arguments) LocalFree(arguments);
    if (!valid || (!filter.empty() && filter != L"sharp" && filter != L"smooth" && filter != L"crt" && filter != L"clarity")) {
        MessageBoxW(nullptr, L"Usage: Birthright.exe [--data <game folder>] [--filter sharp|smooth|crt|clarity] [--fullscreen]",
                    L"Birthright", MB_ICONERROR);
        return 1;
    }
    if (!std::filesystem::is_regular_file(data / L"BRSETUP.CFG") ||
        !std::filesystem::is_regular_file(data / L"STRDAT.DAT")) {
        MessageBoxW(nullptr, L"The prepared Birthright game files are missing. Use --data to choose their folder.",
                    L"Birthright", MB_ICONERROR);
        return 1;
    }
    const auto engine = directory / L"BirthrightEngine.exe";
    // Serialize launches for this working folder so two engines cannot write
    // its saves or settings at the same time.
    auto identity = std::filesystem::weakly_canonical(data).wstring();
    CharUpperBuffW(identity.data(), DWORD(identity.size()));
    unsigned long long hash = 14695981039346656037ull;
    for (wchar_t c : identity) { hash ^= unsigned(c); hash *= 1099511628211ull; }
    const auto mutex_name = L"Local\\NaxGameRestoration-Birthright-" + std::to_wstring(hash);
    HANDLE instance = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
    if (!instance || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (instance) CloseHandle(instance);
        MessageBoxW(nullptr, L"Birthright is already running for this game folder.", L"Birthright", MB_ICONINFORMATION);
        return 1;
    }
    std::wstring command = L"\"" + engine.wstring() + L"\"";
    SetEnvironmentVariableW(L"NAX_BIRTHRIGHT_FILTER", filter.empty() ? nullptr : filter.c_str());
    SetEnvironmentVariableW(L"NAX_BIRTHRIGHT_FULLSCREEN", fullscreen ? L"1" : L"0");
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(engine.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        data.c_str(), &startup, &process)) {
        wchar_t error[256];
        swprintf_s(error, L"Starting Birthright failed (Windows error %lu). Rebuild the Birthright target.", GetLastError());
        MessageBoxW(nullptr, error, L"Birthright", MB_ICONERROR);
        CloseHandle(instance);
        return 1;
    }
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD result = 1;
    GetExitCodeProcess(process.hProcess, &result);
    CloseHandle(process.hProcess);
    CloseHandle(instance);
    return int(result);
}
