/* A stand-in for a trainer, Cheat Engine, Proton's steam.exe or a game, started by
 * the starter in do-not-break.test.mjs. What it does comes from its own file name
 * or from PROBE; what it saw goes, one line each, to the file named in PROBE_OUT. */
#include <windows.h>
#include <stdio.h>
#include <tlhelp32.h>

#ifdef HOLD
/* What a trainer that must start before its game carries. */
const WCHAR *volatile hold_text = L"This trainer needs to launch before the game";
#endif

static void say(const WCHAR *key, const WCHAR *value)
{
    WCHAR path[MAX_PATH], text[2048];
    char bytes[4096];
    if (!GetEnvironmentVariableW(L"PROBE_OUT", path, MAX_PATH)) return;
    _snwprintf(text, 2048, L"%ls\t%ls\n", key, value);
    int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, bytes, sizeof(bytes), NULL, NULL) - 1;
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    DWORD written;
    WriteFile(file, bytes, size, &written, NULL);
    CloseHandle(file);
}

/* "stuck": the first start hangs while the program loads, before anything of it runs, as about one in a hundred does under
 * FEX; "stuck always" every start. The starts are counted in PROBE_OUT. */
static void NTAPI loading(void *module, DWORD reason, void *reserved)
{
    (void)module;
    (void)reserved;
    WCHAR mode[64] = L"", mark[MAX_PATH];
    if (reason != DLL_PROCESS_ATTACH || !GetEnvironmentVariableW(L"PROBE", mode, 64)) return;
    if (lstrcmpW(mode, L"stuck") && lstrcmpW(mode, L"stuck always")) return;
    if (!GetEnvironmentVariableW(L"PROBE_OUT", mark, MAX_PATH - 8)) return;
    say(L"loads", mode);
    lstrcatW(mark, L".first");
    HANDLE first = CreateFileW(mark, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (first != INVALID_HANDLE_VALUE || !lstrcmpW(mode, L"stuck always")) Sleep(INFINITE);
}
__attribute__((section(".CRT$XLB"), used)) PIMAGE_TLS_CALLBACK loading_callback = loading;

static BOOL WINAPI unused_wait(void) { return WaitNamedPipeW(L"\\\\.\\pipe\\gcm-missing", 10); }

int wmain(int argc, WCHAR **argv)
{
    WCHAR mode[64] = L"", value[1024], self[MAX_PATH];
    GetEnvironmentVariableW(L"PROBE", mode, 64);
    GetModuleFileNameW(NULL, self, MAX_PATH);
    const WCHAR *name = wcsrchr(self, L'\\') + 1;
    say(L"started", name);
    for (int i = 1; i < argc; i++) say(L"argument", argv[i]);
    static const WCHAR *const variables[] = {L"WINE_HEAP_ZERO_MEMORY", L"GCM_TABLE", L"GCM_CE_PATH", L"GCM_CE_TABLE"};
    for (int i = 0; i < 4; i++)
        if (GetEnvironmentVariableW(variables[i], value, 1024)) say(variables[i], value);
    DWORD on = 9, size = sizeof(on);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Avalon.Graphics", L"DisableHWAcceleration", RRF_RT_REG_DWORD,
                     NULL, &on, &size) == ERROR_SUCCESS) say(L"software drawing", on ? L"1" : L"0");

    if (!lstrcmpiW(name, L"steam.exe")) {
        /* Proton's: starts the game after a moment, and waits. */
        Sleep(4000);
        WCHAR command[] = L"game.exe";
        STARTUPINFOW startup = {.cb = sizeof(startup)};
        PROCESS_INFORMATION started;
        if (CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &started)) WaitForSingleObject(started.hProcess, 20000);
        return 0;
    }
    if (!lstrcmpiW(name, L"game.exe")) { Sleep(1000); return 0; }
    if (!lstrcmpW(mode, L"pipe") || !lstrcmpW(mode, L"stuck")) {
        Sleep(3000); /* the starter loads its library meanwhile */
        ULONGLONG begun = GetTickCount64();
        unused_wait();
        _snwprintf(value, 1024, L"%llu", GetTickCount64() - begun);
        say(L"pipe wait", value);
        return 0;
    }
    if (!lstrcmpW(mode, L"box")) {
        MessageBoxW(NULL, L"Address not found\nTry again", L"Error Message", MB_OK);
        return 0;
    }
    if (!lstrcmpW(mode, L"window")) {
        _snwprintf(value, 1024, L"%lu", GetCurrentProcessId());
        CreateWindowW(L"STATIC", L"Probe window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 200, NULL, NULL, NULL, NULL);
        say(L"window of", value);
        for (ULONGLONG end = GetTickCount64() + 12000; GetTickCount64() < end; Sleep(50)) {
            MSG message;
            while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        }
        return 5;
    }
    if (!lstrcmpW(mode, L"handoff")) {
        SetEnvironmentVariableW(L"PROBE", L"sleep");
        STARTUPINFOW startup = {.cb = sizeof(startup)};
        PROCESS_INFORMATION started;
        CreateProcessW(self, NULL, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &started);
        Sleep(500);
        return 0;
    }
    if (!lstrcmpW(mode, L"sleep")) Sleep(6000);
    if (!lstrcmpW(mode, L"play")) Sleep(INFINITE);
    return 0;
}
