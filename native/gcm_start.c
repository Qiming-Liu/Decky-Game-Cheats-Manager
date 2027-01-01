/*
 * Starts one trainer program and marks it a Wine system process.
 *
 * Proton's steam.exe treats the game as finished only when every non-system
 * Wine process in the prefix has exited, so a trainer left open keeps the game
 * "running" in Steam. A system process does not count: once the game exits,
 * steam.exe returns and wineserver closes the trainer during its shutdown.
 * On Windows, or a Wine without this call, the program still starts normally.
 *
 * Every start is recorded in .gcm-launch.log beside this program (UTF-8), which
 * the plugin copies into its own log. A detached copy of the starter then
 * follows the program, so the next program on the launcher's list starts at
 * once: whether it opened a window within WATCH_SECONDS, every message box it
 * shows later (title and text) and how it exited. Those go to .gcm-events.log
 * as well, one tab-separated line each, which the plugin shows while the game
 * runs: a trainer that reports an error in a box behind the game, or quits,
 * is not left to fail unseen.
 *
 * A 64-bit program that imports WaitNamedPipeW also gets .gcm-pipewait.dll
 * (beside this program) loaded. It lengthens short pipe waits, without which
 * FLiNG trainers give up on their own window where it starts slowly. For
 * FEX on ARM it also retries code writes that read-only code pages refuse,
 * opens the game so that FEX hears of the memory a cheat allocates, and
 * finds free memory near the game's code in far fewer steps.
 *
 * Some trainers must be running before the game starts (FLiNG's own message:
 * "This trainer needs to launch before the game"): they hook the game while it
 * starts up. Proton starts the game a few seconds after this program, before
 * such a trainer is ready, so for one whose file holds that text the watcher
 * suspends Proton's steam.exe and anything it starts until the trainer shows
 * its window and a few seconds more. The game then starts once the trainer
 * already waits for it.
 *
 * With GCM_GAME_RUNNING set (py_modules/running_start.py) the game runs already:
 * it is never held, and only message boxes go to .gcm-events.log, as "box", so
 * that one hidden behind the trainer can be brought forward.
 *
 * Before a trainer starts, FLiNG records of game processes left by trainers
 * that wineserver closed are emptied (see clear_stale_trainer_records); before
 * Cheat Engine starts, the names it kept from an earlier session go
 * (clear_stale_names).
 *
 * A second argument is passed on to the program: the table Cheat Engine opens.
 * With --ce on ARM64 Wine, its 64-bit executable starts suspended so the
 * compact-context adapter can load before Pascal initializes. --ce-i386 starts
 * the 32-bit build beside the Cheat Engine of the last --ce, with its table (a
 * 32-bit game, see decky_gcm.lua); that build starts as is.
 *
 * Usage: gcm-start.exe "C:\path\to\trainer.exe" ["C:\path\to\table.ct"]
 *        gcm-start.exe --ce "C:\path\to\Cheat Engine.exe" ["C:\path\to\table.ct"]
 *        gcm-start.exe --ce-i386                              (run by the bridge)
 *        gcm-start.exe --watch PID "C:\path\to\trainer.exe"   (started by itself)
 * Exit code: 0 when the program started, 1 otherwise.
 */
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <tlhelp32.h>
#include <wchar.h>

#define PROCESS_WINE_MAKE_PROCESS_SYSTEM 1000
#define LOG_NAME L".gcm-launch.log"
#define EVENTS_NAME L".gcm-events.log"
#define PIPE_WAIT_NAME L".gcm-pipewait.dll"
#define CE_CONTEXT_NAME L".gcm-ce-context.dll"
#define CE_PATH_VARIABLE L"GCM_CE_PATH"
#define CE_TABLE_VARIABLE L"GCM_CE_TABLE"
#define GAME_RUNNING_VARIABLE L"GCM_GAME_RUNNING"
/* Starts of a program that hangs while it loads its library, and how long each may take: two seconds are normal on ARM. */
#define START_ATTEMPTS 3
#define LOAD_PATIENCE 8000
#define LAST_PATIENCE 15000
#define GAVE_UP 2
#define HOOK_ATTEMPTS 5
/* The plugin empties the log after reading it; this only bounds a log nobody reads. */
#define LOG_LIMIT (256 * 1024)
#define WATCH_SECONDS 30
/* A message box has a few controls; a dialog-based trainer window has many. */
#define DIALOG_MAX_CONTROLS 8
#define DIALOG_TEXT 1024
#define DIALOGS_REMEMBERED 64
/* A clean exit this soon is a hand-off to the programs it started. */
#define HAND_OFF_SECONDS 5
/* Text in a trainer that must start before its game (UTF-16 in FLiNG trainers). */
#define HOLD_TEXT L"needs to launch before the game"
/* How long the game stays held once the trainer shows its window, and at most. */
#define HOLD_GRACE_MS 5000
#define HOLD_LIMIT_MS 60000
#define HOLD_POLL_MS 20
#define HELD_MAX 16

typedef LONG(NTAPI *set_information_process)(HANDLE, ULONG, PVOID, ULONG);
typedef LONG(NTAPI *process_call)(HANDLE);
typedef BOOL(WINAPI *is_wow64_process2)(HANDLE, USHORT *, USHORT *);
typedef LONG(NTAPI *rtl_process_machines)(HANDLE, USHORT *, USHORT *);

static WCHAR log_path[MAX_PATH + 32];
static WCHAR events_path[MAX_PATH + 32];
/* The program joins a game that runs already; its watcher inherits the variable. */
static BOOL game_running;

/* `path` becomes the file `name` beside this program, or empty. */
static void beside_self(WCHAR *path, const WCHAR *name)
{
    DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!length || length >= MAX_PATH) {
        path[0] = 0;
        return;
    }
    WCHAR *file = path + length;
    while (file > path && file[-1] != L'\\' && file[-1] != L'/') file--;
    lstrcpyW(file, name);
}

static void init_log(void)
{
    beside_self(log_path, LOG_NAME);
    game_running = GetEnvironmentVariableW(GAME_RUNNING_VARIABLE, NULL, 0) != 0;
    beside_self(events_path, EVENTS_NAME);
}

/* Appends UTF-16 text as UTF-8; a file over LOG_LIMIT starts again. Failures are ignored. */
static void append(const WCHAR *path, const WCHAR *text, int used)
{
    if (!path[0] || used <= 0) return;
    int size = WideCharToMultiByte(CP_UTF8, 0, text, used, NULL, 0, NULL, NULL);
    if (size <= 0) return;
    char *bytes = HeapAlloc(GetProcessHeap(), 0, size);
    if (!bytes) return;
    WideCharToMultiByte(CP_UTF8, 0, text, used, bytes, size, NULL, NULL);
    HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER length;
        if (GetFileSizeEx(file, &length) && length.QuadPart > LOG_LIMIT) {
            CloseHandle(file);
            file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        }
    }
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(file, bytes, (DWORD)size, &written, NULL);
        CloseHandle(file);
    }
    HeapFree(GetProcessHeap(), 0, bytes);
}

/* Appends one line, prefixed with the local time. */
static void log_line(const WCHAR *format, ...)
{
    WCHAR text[2048];
    SYSTEMTIME now;
    GetLocalTime(&now);
    int used = _snwprintf(text, 64, L"%04u-%02u-%02u %02u:%02u:%02u starter: ", now.wYear, now.wMonth,
                          now.wDay, now.wHour, now.wMinute, now.wSecond);
    if (used < 0) return;
    va_list args;
    va_start(args, format);
    int added = _vsnwprintf(text + used, ARRAYSIZE(text) - used - 2, format, args);
    va_end(args);
    used = added < 0 ? (int)ARRAYSIZE(text) - 3 : used + added;
    text[used++] = L'\n';
    text[used] = 0;
    append(log_path, text, used);
}

/*
 * Appends one event line: Unix time, pid, kind, program file name and text,
 * separated by tabs. Backslashes, tabs and line breaks in the text are written
 * as \\, \t and \n, so one line is one event.
 */
static void event(const WCHAR *kind, DWORD pid, const WCHAR *program, const WCHAR *format, ...)
{
    WCHAR detail[DIALOG_TEXT + 256];
    if (game_running) {
        if (lstrcmpW(kind, L"dialog") != 0) return;
        kind = L"box";
    }
    va_list args;
    va_start(args, format);
    int length = _vsnwprintf(detail, ARRAYSIZE(detail) - 1, format, args);
    va_end(args);
    if (length < 0) length = ARRAYSIZE(detail) - 1;
    detail[length] = 0;

    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    ULONGLONG ticks = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    WCHAR text[ARRAYSIZE(detail) * 2 + MAX_PATH + 64];
    int used = _snwprintf(text, 64 + MAX_PATH, L"%llu\t%lu\t%ls\t%ls\t", (ticks - 116444736000000000ULL) / 10000000ULL,
                          pid, kind, program);
    if (used < 0) return;
    for (const WCHAR *c = detail; *c && used < (int)ARRAYSIZE(text) - 3; c++) {
        if (*c == L'\r') continue;
        if (*c == L'\\' || *c == L'\t' || *c == L'\n') {
            text[used++] = L'\\';
            text[used++] = *c == L'\t' ? L't' : *c == L'\n' ? L'n' : L'\\';
        } else {
            text[used++] = *c;
        }
    }
    text[used++] = L'\n';
    text[used] = 0;
    append(events_path, text, used);
}

static LONG make_system(HANDLE process)
{
    set_information_process set = (set_information_process)(void (*)(void))GetProcAddress(
        GetModuleHandleW(L"ntdll.dll"), "NtSetInformationProcess");
    if (!set) return -1;
    HANDLE shutdown_event = NULL;
    LONG status = set(process, PROCESS_WINE_MAKE_PROCESS_SYSTEM, &shutdown_event, sizeof(shutdown_event));
    if (status == 0 && shutdown_event) CloseHandle(shutdown_event);
    return status;
}

static const WCHAR *machine_name(USHORT machine)
{
    switch (machine) {
    case IMAGE_FILE_MACHINE_UNKNOWN: return L"native";
    case IMAGE_FILE_MACHINE_I386: return L"x86";
    case IMAGE_FILE_MACHINE_AMD64: return L"x64";
    case 0xAA64: return L"arm64";
    default: return L"other";
    }
}

/* The program's architecture and the system's. ntdll is asked first: DroidDeck's
 * Proton has IsWow64Process2 tell x64 programs that an ARM64 system is x64. */
static BOOL process_machines(HANDLE process, USHORT *own, USHORT *native)
{
    rtl_process_machines ask = (rtl_process_machines)(void (*)(void))GetProcAddress(
        GetModuleHandleW(L"ntdll.dll"), "RtlWow64GetProcessMachines");
    if (ask) return ask(process, own, native) >= 0;
    is_wow64_process2 query = (is_wow64_process2)(void (*)(void))GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2");
    return query && query(process, own, native);
}

static void log_machine(HANDLE process, DWORD pid)
{
    USHORT own = 0, native = 0;
    if (process_machines(process, &own, &native))
        log_line(L"pid %lu runs as %ls on %ls", pid, machine_name(own), machine_name(native));
}

static const WCHAR *file_name(const WCHAR *path)
{
    const WCHAR *name = path + lstrlenW(path);
    while (name > path && name[-1] != L'\\' && name[-1] != L'/') name--;
    return name;
}

/* Reads `size` bytes at file offset `offset`; FALSE when the file is shorter. */
static BOOL read_at(HANDLE file, DWORD offset, void *buffer, DWORD size)
{
    OVERLAPPED at;
    ZeroMemory(&at, sizeof(at));
    at.Offset = offset;
    DWORD read = 0;
    return ReadFile(file, buffer, size, &read, &at) && read == size;
}

/* File offset of an address in the loaded image, or 0 outside every section. */
static DWORD file_offset(const IMAGE_SECTION_HEADER *sections, WORD count, DWORD rva)
{
    for (WORD i = 0; i < count; i++) {
        DWORD size = max(sections[i].Misc.VirtualSize, sections[i].SizeOfRawData);
        if (rva >= sections[i].VirtualAddress && rva - sections[i].VirtualAddress < size)
            return rva - sections[i].VirtualAddress + sections[i].PointerToRawData;
    }
    return 0;
}

/* True for a 64-bit program whose own imports name WaitNamedPipeW, or for any 64-bit program with `any`. */
static BOOL waits_for_pipes(const WCHAR *path, BOOL any)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    BOOL found = FALSE;
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    if (!read_at(file, 0, &dos, sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE
        || !read_at(file, dos.e_lfanew, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE
        || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        goto done;
    if (any) {
        found = TRUE;
        goto done;
    }
    WORD count = nt.FileHeader.NumberOfSections;
    if (count == 0 || count > 96) goto done;
    IMAGE_SECTION_HEADER sections[96];
    DWORD table = dos.e_lfanew + FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader) + nt.FileHeader.SizeOfOptionalHeader;
    if (!read_at(file, table, sections, count * sizeof(IMAGE_SECTION_HEADER))) goto done;
    DWORD imports = file_offset(sections, count, nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (DWORD entry_index = 0; imports && entry_index < 256 && !found; entry_index++) {
        IMAGE_IMPORT_DESCRIPTOR entry;
        if (!read_at(file, imports + entry_index * sizeof(entry), &entry, sizeof(entry)) || !entry.Name) break;
        DWORD thunks = file_offset(sections, count, entry.OriginalFirstThunk ? entry.OriginalFirstThunk : entry.FirstThunk);
        for (DWORD index = 0; thunks && index < 4096 && !found; index++) {
            ULONGLONG thunk;
            if (!read_at(file, thunks + index * sizeof(thunk), &thunk, sizeof(thunk)) || !thunk) break;
            if (thunk & IMAGE_ORDINAL_FLAG64) continue;
            /* An import by name: a 2-byte hint, then the name. */
            char name[sizeof("WaitNamedPipeW")];
            DWORD at = file_offset(sections, count, (DWORD)thunk);
            found = at && read_at(file, at + 2, name, sizeof(name)) && memcmp(name, "WaitNamedPipeW", sizeof(name)) == 0;
        }
    }
done:
    CloseHandle(file);
    return found;
}

static BOOL has_module(HANDLE process, const WCHAR *path)
{
    HMODULE modules[512];
    DWORD needed = 0;
    if (!K32EnumProcessModulesEx(process, modules, sizeof(modules), &needed, LIST_MODULES_ALL)) return FALSE;
    for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < ARRAYSIZE(modules); i++) {
        WCHAR name[MAX_PATH];
        if (K32GetModuleFileNameExW(process, modules[i], name, MAX_PATH) && lstrcmpiW(name, path) == 0) return TRUE;
    }
    return FALSE;
}

static BOOL arm64_wine(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!GetProcAddress(ntdll, "wine_get_version")) return FALSE;
    USHORT own = 0, native = 0;
    return process_machines(GetCurrentProcess(), &own, &native) && native == 0xaa64;
}

/* One of Cheat Engine's own builds beside PATH (its launcher stub or another build). */
static BOOL ce_executable(const WCHAR *path, const WCHAR *executable, WCHAR *target)
{
    if (lstrlenW(path) >= MAX_PATH) return FALSE;
    lstrcpyW(target, path);
    WCHAR *name = target + (file_name(target) - target);
    if (name - target + lstrlenW(executable) + 1 > MAX_PATH) return FALSE;
    lstrcpyW(name, executable);
    DWORD attributes = GetFileAttributesW(target);
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

/* A variable this process inherited, if it fits a path. */
static BOOL environment_path(const WCHAR *name, WCHAR *value)
{
    DWORD length = GetEnvironmentVariableW(name, value, MAX_PATH);
    return length > 0 && length < MAX_PATH;
}

static BOOL load_ce_context(HANDLE process, DWORD pid, DWORD patience)
{
    WCHAR library[MAX_PATH];
    DWORD length = GetModuleFileNameW(NULL, library, MAX_PATH);
    if (!length || length >= MAX_PATH) return FALSE;
    WCHAR *name = library + (file_name(library) - library);
    if (name - library + ARRAYSIZE(CE_CONTEXT_NAME) > MAX_PATH) return FALSE;
    lstrcpyW(name, CE_CONTEXT_NAME);
    if (GetFileAttributesW(library) == INVALID_FILE_ATTRIBUTES) {
        log_line(L"cannot prepare Cheat Engine: missing %ls", CE_CONTEXT_NAME);
        return FALSE;
    }
    LPTHREAD_START_ROUTINE load = (LPTHREAD_START_ROUTINE)(void (*)(void))GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    SIZE_T size = (lstrlenW(library) + 1) * sizeof(WCHAR);
    void *remote = VirtualAllocEx(process, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    HANDLE thread = NULL;
    if (remote && WriteProcessMemory(process, remote, library, size, NULL))
        thread = CreateRemoteThread(process, NULL, 0, load, remote, 0, NULL);
    DWORD error = thread ? 0 : GetLastError();
    DWORD waited = thread ? WaitForSingleObject(thread, patience) : WAIT_FAILED;
    BOOL loaded = waited == WAIT_OBJECT_0 && has_module(process, library);
    if (thread) CloseHandle(thread);
    /* A timed-out loader may still use its argument; terminating the suspended
     * child below releases it. Never free that argument while it is in use. */
    if (remote && waited != WAIT_TIMEOUT) VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    if (loaded) log_line(L"pid %lu prepared for compact Pascal contexts", pid);
    else log_line(L"could not prepare Cheat Engine pid %lu: loader wait %lu, error %lu", pid, waited, error);
    return loaded;
}

/*
 * Loads .gcm-pipewait.dll into the started program. The program needs a
 * moment to initialize first, so this tries a few times; the library itself
 * refuses to stay when it finds nothing to patch. SUSPENDED: the program has
 * not run yet, so one attempt at once is enough. Returns whether it is loaded
 * or not needed; `stuck` is set when the program did not finish loading it.
 */
static BOOL lengthen_pipe_waits(HANDLE process, DWORD pid, const WCHAR *path, BOOL suspended, DWORD patience, BOOL *stuck)
{
    WCHAR library[MAX_PATH];
    DWORD length = GetModuleFileNameW(NULL, library, MAX_PATH);
    if (!length || length >= MAX_PATH) return TRUE;
    WCHAR *name = library + length;
    while (name > library && name[-1] != L'\\' && name[-1] != L'/') name--;
    if (name - library + ARRAYSIZE(PIPE_WAIT_NAME) > MAX_PATH) return TRUE;
    lstrcpyW(name, PIPE_WAIT_NAME);
    /* On ARM every 64-bit trainer needs it, or its changes to the game's code go unnoticed (gcm_code_notice.h). */
    if (GetFileAttributesW(library) == INVALID_FILE_ATTRIBUTES || !waits_for_pipes(path, suspended)) return TRUE;

    LPTHREAD_START_ROUTINE load = (LPTHREAD_START_ROUTINE)(void (*)(void))GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    SIZE_T size = (lstrlenW(library) + 1) * sizeof(WCHAR);
    DWORD error = 0;
    for (int attempt = 1; attempt <= (suspended ? 1 : HOOK_ATTEMPTS); attempt++) {
        if (!suspended) Sleep(300);
        if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) return TRUE;
        void *remote = VirtualAllocEx(process, NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        HANDLE thread = NULL;
        if (remote && WriteProcessMemory(process, remote, library, size, NULL))
            thread = CreateRemoteThread(process, NULL, 0, load, remote, 0, NULL);
        error = thread ? 0 : GetLastError();
        DWORD waited = thread ? WaitForSingleObject(thread, patience) : WAIT_FAILED;
        *stuck = waited == WAIT_TIMEOUT;
        if (thread) CloseHandle(thread);
        /* A loader that is still busy may yet read its argument. */
        if (remote && waited != WAIT_TIMEOUT) VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        if (thread && has_module(process, library)) {
            log_line(L"pid %lu waits longer for its pipes (attempt %d%ls)", pid, attempt, suspended ? L", before it ran" : L"");
            return TRUE;
        }
    }
    log_line(L"could not lengthen the pipe waits of pid %lu: error %lu", pid, error);
    return FALSE;
}

/* Whether the process `pid` recorded in `file` as `name` (may be empty) is gone,
 * runs another program, or started after the record was written (a record dated
 * in the future counts as stale too). */
static BOOL record_is_stale(DWORD pid, const WCHAR *name, const WCHAR *file)
{
    WIN32_FILE_ATTRIBUTE_DATA attributes;
    if (!GetFileAttributesExW(file, GetFileExInfoStandard, &attributes)) return FALSE;
    /* Written "later than now": the clock went back since, so the times say nothing. */
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    if (CompareFileTime(&attributes.ftLastWriteTime, &now) > 0) return TRUE;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return GetLastError() == ERROR_INVALID_PARAMETER;
    FILETIME created, exited, kernel, user;
    WCHAR image[MAX_PATH];
    DWORD code, size = MAX_PATH;
    BOOL stale = (GetExitCodeProcess(process, &code) && code != STILL_ACTIVE)
                 || (name[0] && QueryFullProcessImageNameW(process, 0, image, &size)
                     && lstrcmpiW(file_name(image), name) != 0)
                 || (GetProcessTimes(process, &created, &exited, &kernel, &user)
                     && CompareFileTime(&created, &attributes.ftLastWriteTime) > 0);
    CloseHandle(process);
    return stale;
}

/* A FLiNG trainer records the game process it attached to in
 * %LOCALAPPDATA%\FLiNGTrainer\trainer-logs\<trainer>\info.ini ([Game] Pid) and
 * empties the value when it exits. Closed by wineserver together with the game
 * (or left behind by a crash) it never does. A new wineserver hands out the same
 * process IDs again, so on the next start the game often has the recorded ID,
 * and the trainer refuses to work: "Previous trainer instance did not exit
 * properly or multiple instances of this trainer are running". A record whose
 * process is gone, runs another program or started after the record was
 * written belongs to no running trainer: empty it the way the trainer itself
 * would have. */
static void clear_stale_trainer_records(void)
{
    WCHAR base[MAX_PATH], pattern[MAX_PATH + 32], file[2 * MAX_PATH], value[32], name[MAX_PATH];
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (!length || length >= MAX_PATH) return;
    _snwprintf(pattern, MAX_PATH + 32, L"%ls\\FLiNGTrainer\\trainer-logs\\*", base);
    pattern[MAX_PATH + 31] = 0;
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(pattern, &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || found.cFileName[0] == L'.') continue;
        _snwprintf(file, 2 * MAX_PATH, L"%ls\\FLiNGTrainer\\trainer-logs\\%ls\\info.ini", base, found.cFileName);
        file[2 * MAX_PATH - 1] = 0;
        GetPrivateProfileStringW(L"Game", L"Pid", L"", value, 32, file);
        DWORD pid = wcstoul(value, NULL, 10);
        if (!pid) continue;
        GetPrivateProfileStringW(L"Game", L"Process", L"", name, MAX_PATH, file);
        if (!record_is_stale(pid, name, file)) continue;
        BOOL cleared = WritePrivateProfileStringW(L"Game", L"Pid", L"", file);
        log_line(L"%ls the stale game process %lu that %ls records", cleared ? L"cleared" : L"could not clear", pid,
                 file);
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

/* Whether a Cheat Engine runs in this prefix. */
static BOOL cheat_engine_runs(void)
{
    BOOL found = FALSE;
    PROCESSENTRY32W entry = {.dwSize = sizeof(entry)};
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (list == INVALID_HANDLE_VALUE) return TRUE;
    for (BOOL more = Process32FirstW(list, &entry); more && !found; more = Process32NextW(list, &entry))
        found = !_wcsnicmp(entry.szExeFile, L"cheatengine-", 12);
    CloseHandle(list);
    return found;
}

/* Cheat Engine writes the names a table's scripts make, with their addresses, to
 * %TEMP%\Cheat Engine Symbols\cesymbols.xml, by the game's process ID and name,
 * for other Cheat Engines on the same game. In a new wineserver the game often has
 * the same ID again. Cheat Engine then takes the last session's addresses for this
 * one's: the speed hack believes it is in place and does nothing, and a script can
 * write to memory that is something else now. Without a running Cheat Engine the
 * file belongs to nobody. */
static void clear_stale_names(void)
{
    WCHAR file[MAX_PATH + 48];
    DWORD length = GetTempPathW(MAX_PATH, file);
    if (!length || length >= MAX_PATH || cheat_engine_runs()) return;
    lstrcatW(file, L"Cheat Engine Symbols\\cesymbols.xml");
    if (DeleteFileW(file)) log_line(L"cleared the names Cheat Engine kept from an earlier session");
}

static void start_watcher(HANDLE program, DWORD pid, const WCHAR *path)
{
    WCHAR self[MAX_PATH];
    DWORD length = GetModuleFileNameW(NULL, self, MAX_PATH);
    if (!length || length >= MAX_PATH) return;
    size_t size = length + lstrlenW(path) + 40;
    WCHAR *command = HeapAlloc(GetProcessHeap(), 0, size * sizeof(WCHAR));
    if (!command) return;
    _snwprintf(command, size, L"\"%ls\" --watch %lu \"%ls\"", self, pid, path);
    command[size - 1] = 0;
    STARTUPINFOW startup;
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION started;
    if (CreateProcessW(self, command, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &startup, &started)) {
        /* A handle of its own, never used: a program that ends before the watcher looks for it
         * can still be opened by its pid then, and its exit code read. */
        HANDLE kept;
        DuplicateHandle(GetCurrentProcess(), program, started.hProcess, &kept, 0, FALSE, DUPLICATE_SAME_ACCESS);
        CloseHandle(started.hThread);
        CloseHandle(started.hProcess);
    } else {
        log_line(L"could not follow pid %lu: error %lu", pid, GetLastError());
    }
    HeapFree(GetProcessHeap(), 0, command);
}

struct windows {
    DWORD pid;
    int visible, hidden;
    WCHAR title[128];
    RECT rect;
};

static BOOL CALLBACK count_window(HWND window, LPARAM data)
{
    struct windows *found = (struct windows *)data;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != found->pid) return TRUE;
    if (!IsWindowVisible(window)) {
        found->hidden++;
        return TRUE;
    }
    if (!found->visible++) {
        GetWindowTextW(window, found->title, ARRAYSIZE(found->title));
        GetWindowRect(window, &found->rect);
    }
    return TRUE;
}

struct dialogs {
    DWORD pid;
    HWND seen[DIALOGS_REMEMBERED];
    int count;
    const WCHAR *name;
};

struct dialog_text {
    WCHAR text[DIALOG_TEXT];
    int length, controls;
};

/* Collects the text of a dialog's labels and text fields; buttons are left out. */
static BOOL CALLBACK collect_text(HWND control, LPARAM data)
{
    struct dialog_text *found = (struct dialog_text *)data;
    found->controls++;
    WCHAR kind[32];
    if (!GetClassNameW(control, kind, ARRAYSIZE(kind))) return TRUE;
    BOOL label = lstrcmpiW(kind, L"Static") == 0;
    if (!label && lstrcmpiW(kind, L"Edit") != 0) return TRUE;
    if (label && (GetWindowLongW(control, GWL_STYLE) & SS_TYPEMASK) == SS_ICON) return TRUE;
    int room = ARRAYSIZE(found->text) - found->length - 2;
    if (room <= 1) return TRUE;
    if (found->length) found->text[found->length++] = L'\n';
    int added = GetWindowTextW(control, found->text + found->length, room);
    if (added > 0) found->length += added;
    else if (found->length) found->length--;
    found->text[found->length] = 0;
    return TRUE;
}

/* Records each message box a program shows, once: a standard dialog with a
 * few controls. A trainer whose own window is a dialog has many more. */
static BOOL CALLBACK find_dialog(HWND window, LPARAM data)
{
    struct dialogs *state = (struct dialogs *)data;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid != state->pid || !IsWindowVisible(window)) return TRUE;
    for (int i = 0; i < state->count; i++)
        if (state->seen[i] == window) return TRUE;
    WCHAR kind[16];
    if (!GetClassNameW(window, kind, ARRAYSIZE(kind)) || lstrcmpW(kind, L"#32770") != 0) return TRUE;
    struct dialog_text found;
    ZeroMemory(&found, sizeof(found));
    EnumChildWindows(window, collect_text, (LPARAM)&found);
    if (found.controls > DIALOG_MAX_CONTROLS || !found.length) return TRUE;
    if (state->count < DIALOGS_REMEMBERED) state->seen[state->count++] = window;
    else return TRUE;
    WCHAR title[128];
    if (!GetWindowTextW(window, title, ARRAYSIZE(title))) title[0] = 0;
    event(L"dialog", state->pid, state->name, L"%ls\n%ls", title, found.text);
    log_line(L"%ls (pid %lu) shows a message box \"%ls\"", state->name, state->pid, title);
    return TRUE;
}

/* True when the file at `path` holds `text` as UTF-16. */
static BOOL file_has_text(const WCHAR *path, const WCHAR *text)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    const BYTE *wanted = (const BYTE *)text;
    DWORD size = lstrlenW(text) * sizeof(WCHAR), chunk = 1 << 20;
    BYTE *buffer = HeapAlloc(GetProcessHeap(), 0, chunk + size);
    BOOL found = FALSE;
    DWORD kept = 0, read = 0;
    /* Each chunk is searched together with the end of the one before it. */
    while (buffer && !found && ReadFile(file, buffer + kept, chunk, &read, NULL) && read) {
        DWORD length = kept + read;
        for (DWORD at = 0; at + size <= length && !found; at++)
            found = buffer[at] == wanted[0] && memcmp(buffer + at, wanted, size) == 0;
        kept = length < size ? length : size - 1;
        memmove(buffer, buffer + length - kept, kept);
    }
    if (buffer) HeapFree(GetProcessHeap(), 0, buffer);
    CloseHandle(file);
    return found;
}

struct hold {
    process_call suspend, resume;
    DWORD steam;
    int count;
    DWORD pids[HELD_MAX];
    HANDLE processes[HELD_MAX];
    volatile LONG released;
    int resumed;
};

static struct hold hold;

/* True for a program inside the Windows folder: Wine's own, like its desktop (explorer.exe). */
static BOOL wine_program(HANDLE process)
{
    WCHAR image[MAX_PATH], windows[MAX_PATH];
    DWORD size = ARRAYSIZE(image);
    UINT length = GetWindowsDirectoryW(windows, ARRAYSIZE(windows));
    if (!QueryFullProcessImageNameW(process, 0, image, &size) || !length || length >= ARRAYSIZE(windows)) return TRUE;
    return size > length && image[length] == L'\\'
        && CompareStringOrdinal(image, (int)length, windows, (int)length, TRUE) == CSTR_EQUAL;
}

/* Resumes everything held, once, whichever of the watcher and its safety thread comes first. */
static void release_held(void)
{
    if (InterlockedExchange(&hold.released, 1)) return;
    for (int i = 0; i < hold.count; i++) {
        if (!hold.processes[i]) continue;
        hold.resume(hold.processes[i]);
        CloseHandle(hold.processes[i]);
        hold.resumed++;
    }
}

/* Lets the game go even if the watcher itself gets stuck while it holds it. */
static DWORD WINAPI release_later(void *unused)
{
    (void)unused;
    Sleep(HOLD_LIMIT_MS + 10000);
    if (!hold.released) log_line(L"the hold outlived its limit; releasing the game");
    release_held();
    return 0;
}

static void hold_process(struct hold *hold, DWORD pid, const WCHAR *name)
{
    for (int i = 0; i < hold->count; i++)
        if (hold->pids[i] == pid) return;
    if (hold->count == HELD_MAX) return;
    HANDLE process = OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process && pid != hold->steam && wine_program(process)) {
        /* Remembered, so it is not looked at again every poll; it keeps running. */
        CloseHandle(process);
        hold->pids[hold->count] = pid;
        hold->processes[hold->count++] = NULL;
        return;
    }
    LONG status = process ? hold->suspend(process) : -1;
    if (status != 0) {
        log_line(L"could not hold %ls (pid %lu): status 0x%08lx, error %lu", name, pid, status, GetLastError());
        if (process) CloseHandle(process);
        /* Remembered anyway, so it is not tried again every poll. */
        hold->pids[hold->count] = pid;
        hold->processes[hold->count++] = NULL;
        return;
    }
    hold->pids[hold->count] = pid;
    hold->processes[hold->count++] = process;
    log_line(L"held %ls (pid %lu) until the trainer is ready", name, pid);
}

/* Suspends Proton's steam.exe and every process it starts, as they appear. */
static void hold_new_processes(struct hold *hold)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        if (!hold->steam && lstrcmpiW(entry.szExeFile, L"steam.exe") == 0) hold->steam = entry.th32ProcessID;
        if (hold->steam && (entry.th32ProcessID == hold->steam || entry.th32ParentProcessID == hold->steam))
            hold_process(hold, entry.th32ProcessID, entry.szExeFile);
    }
    CloseHandle(snapshot);
}

/*
 * Keeps the game from starting until a trainer that must run first is ready:
 * its window has been visible for HOLD_GRACE_MS. Gives up after HOLD_LIMIT_MS
 * or when the trainer exits. Returns the whole seconds it took.
 */
static int hold_game(HANDLE trainer, DWORD pid, const WCHAR *name)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    hold.suspend = (process_call)(void (*)(void))GetProcAddress(ntdll, "NtSuspendProcess");
    hold.resume = (process_call)(void (*)(void))GetProcAddress(ntdll, "NtResumeProcess");
    if (!hold.suspend || !hold.resume) return 0;
    log_line(L"%ls (pid %lu) must start before the game: holding the game until it is ready", name, pid);
    HANDLE safety = CreateThread(NULL, 0, release_later, NULL, 0, NULL);
    if (safety) CloseHandle(safety);
    DWORD begun = GetTickCount(), shown = 0;
    const WCHAR *reason = L"time limit";
    for (;;) {
        hold_new_processes(&hold);
        DWORD now = GetTickCount();
        if (WaitForSingleObject(trainer, HOLD_POLL_MS) == WAIT_OBJECT_0) {
            reason = L"trainer exited";
            break;
        }
        if (!shown) {
            struct windows found;
            ZeroMemory(&found, sizeof(found));
            found.pid = pid;
            EnumWindows(count_window, (LPARAM)&found);
            if (found.visible) shown = now;
        }
        if (shown && now - shown >= HOLD_GRACE_MS) {
            reason = L"trainer ready";
            break;
        }
        if (now - begun >= HOLD_LIMIT_MS) break;
    }
    release_held();
    int seconds = (int)((GetTickCount() - begun) / 1000);
    log_line(L"released %d held processes after %d s (%ls)", hold.resumed, seconds, reason);
    event(L"hold", pid, name, L"%d %d %ls", seconds, hold.resumed, reason);
    return seconds;
}

/*
 * A program that ends cleanly this soon handed its work to the programs it
 * started (Cheat Engine.exe starts the build for this CPU and exits): those
 * are followed in its place.
 *
 * A program that ends later may have started itself again: a FLiNG trainer
 * stuck on an error does that when its game exits. With `restart` only a child
 * running the same program is taken.
 *
 * Neither is a system process by itself and would keep the game running in
 * Steam, so both are made one like the first program.
 */
static void follow_children(DWORD pid, const WCHAR *name, BOOL restart)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    int followed = 0;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && followed < 4; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ParentProcessID != pid || entry.th32ProcessID == GetCurrentProcessId()) continue;
        if (restart && lstrcmpiW(entry.szExeFile, name) != 0) continue;
        HANDLE child = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_SET_INFORMATION, FALSE,
                                   entry.th32ProcessID);
        if (!child) continue;
        WCHAR image[MAX_PATH];
        DWORD size = ARRAYSIZE(image);
        if (WaitForSingleObject(child, 0) == WAIT_TIMEOUT && !wine_program(child)
            && QueryFullProcessImageNameW(child, 0, image, &size)) {
            const WCHAR *system = make_system(child) == 0 ? L"yes" : L"failed";
            if (restart) {
                log_line(L"%ls (pid %lu) started itself again as pid %lu (system process: %ls)", name, pid,
                         entry.th32ProcessID, system);
            } else {
                log_line(L"%ls (pid %lu) handed over to %ls (pid %lu, system process: %ls)", name, pid,
                         entry.szExeFile, entry.th32ProcessID, system);
            }
            event(L"handoff", pid, name, L"%lu %ls", entry.th32ProcessID, entry.szExeFile);
            /* A copy is not watched: the watcher would hold the next game for it again. */
            if (!restart) start_watcher(child, entry.th32ProcessID, image);
            followed++;
        }
        CloseHandle(child);
    }
    CloseHandle(snapshot);
}

/* Milliseconds of wall-clock time. Wine's tick count and performance counter
 * can run fast where the TSC is mis-timed (a VM read 30 s as 32.8 s), while
 * waits end on time, so the seconds come from the system clock. */
static ULONGLONG now_ms(void)
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return (((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime) / 10000;
}

/* Milliseconds since `start`; 0 if the clock was set back. */
static ULONGLONG since(ULONGLONG start)
{
    ULONGLONG now = now_ms();
    return now > start ? now - start : 0;
}

/* A console program's window belongs to Wine's conhost.exe, which the program starts.
 * Left an ordinary process, it would keep the game running in Steam. */
static BOOL adopt_console(DWORD pid)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return FALSE;
    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    BOOL adopted = FALSE;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !adopted; more = Process32NextW(snapshot, &entry)) {
        if (entry.th32ParentProcessID != pid || lstrcmpiW(entry.szExeFile, L"conhost.exe") != 0) continue;
        HANDLE console = OpenProcess(PROCESS_SET_INFORMATION, FALSE, entry.th32ProcessID);
        if (!console) continue;
        adopted = make_system(console) == 0;
        log_line(L"pid %lu has a console window, pid %lu (system process: %ls)", pid, entry.th32ProcessID,
                 adopted ? L"yes" : L"failed");
        CloseHandle(console);
    }
    CloseHandle(snapshot);
    return adopted;
}

/* Set by the window event hook when one of the program's windows is shown. */
static BOOL window_shown;

static void CALLBACK on_show(HWINEVENTHOOK hook, DWORD kind, HWND window, LONG object, LONG child, DWORD thread,
                             DWORD time)
{
    (void)hook; (void)kind; (void)thread; (void)time;
    /* Only top-level windows: a dialog's controls are shown with it. */
    if (object == OBJID_WINDOW && child == CHILDID_SELF && GetAncestor(window, GA_PARENT) == GetDesktopWindow())
        window_shown = TRUE;
}

/*
 * Follows a started program until it exits: whether it opens a window within
 * WATCH_SECONDS, each message box it shows, and its exit code. It is a Wine
 * system process, so wineserver ends it with the game.
 *
 * Wine tells it when one of the program's windows is shown (an out-of-context
 * window event hook), so once a window is up it sleeps until another is shown or
 * the program exits. Until then it also looks once a second: a window can be shown
 * before the hook is set, or not be counted yet when its event arrives. Where the
 * hook cannot be set, it looks once a second throughout.
 */
static int watch(const WCHAR *pid_text, const WCHAR *path)
{
    /* Like the trainer, the watcher must not keep the game running in Steam. */
    make_system(GetCurrentProcess());
    DWORD pid = wcstoul(pid_text, NULL, 10);
    const WCHAR *name = file_name(path);
    HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    int held = 0;
    if (process && !game_running && file_has_text(path, HOLD_TEXT)) held = hold_game(process, pid, name);
    if (!process) {
        log_line(L"cannot follow %ls (pid %lu): error %lu", name, pid, GetLastError());
        event(L"unwatched", pid, name, L"%lu", GetLastError());
        return 1;
    }
    struct windows found;
    ZeroMemory(&found, sizeof(found));
    struct dialogs dialogs;
    ZeroMemory(&dialogs, sizeof(dialogs));
    dialogs.pid = pid;
    dialogs.name = name;
    BOOL shown = FALSE, reported = FALSE, console = FALSE;
    HWINEVENTHOOK hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, NULL, on_show, pid, 0,
                                         WINEVENT_OUTOFCONTEXT);
    if (!hook) log_line(L"follows %ls (pid %lu) once a second: no window events (error %lu)", name, pid,
                        GetLastError());
    ULONGLONG started = now_ms();
    for (;;) {
        DWORD timeout = hook && (shown || reported) ? INFINITE : 1000;
        DWORD woke = MsgWaitForMultipleObjects(1, &process, FALSE, timeout, QS_ALLINPUT);
        int second = held + (int)((since(started) + 999) / 1000);
        if (woke == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(process, &code);
            log_line(L"%ls (pid %lu) exited after %d s with code 0x%08lx", name, pid, second, code);
            event(L"exit", pid, name, L"0x%08lx %d", code, second);
            /* Its console stays while a program it started uses it. */
            if (!console) adopt_console(pid);
            follow_children(pid, name, !(code == 0 && second - held <= HAND_OFF_SECONDS));
            break;
        }
        if (woke == WAIT_OBJECT_0 + 1) {
            /* Window events arrive as sent messages, handled while the queue is read. */
            MSG message;
            while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            if (!window_shown) continue;
        } else if (woke == WAIT_FAILED) {
            Sleep(1000);
        }
        window_shown = FALSE;
        if (!shown) {
            if (!console) console = adopt_console(pid);
            ZeroMemory(&found, sizeof(found));
            found.pid = pid;
            EnumWindows(count_window, (LPARAM)&found);
            if (found.visible) {
                shown = TRUE;
                log_line(L"%ls (pid %lu) opened a window after %d s: \"%ls\" %ldx%ld at %ld,%ld (%d visible, %d hidden)",
                         name, pid, second, found.title, found.rect.right - found.rect.left,
                         found.rect.bottom - found.rect.top, found.rect.left, found.rect.top, found.visible,
                         found.hidden);
                event(L"window", pid, name, L"%d %ls", second, found.title);
            } else if (!reported && second >= WATCH_SECONDS) {
                reported = TRUE;
                log_line(L"%ls (pid %lu) still runs after %d s without a visible window (%d hidden)", name, pid,
                         WATCH_SECONDS, found.hidden);
                event(L"nowindow", pid, name, L"%d", WATCH_SECONDS);
            }
        }
        if (shown) EnumWindows(find_dialog, (LPARAM)&dialogs);
    }
    if (hook) UnhookWinEvent(hook);
    CloseHandle(process);
    return 0;
}

/* A WPF trainer window drawn through Direct3D (DXVK in Proton) can stay black
 * under gamescope: taps reach it, but nothing on screen changes, so it seems to
 * ignore them. Drawn in software it updates. WPF reads this per-user setting
 * when it starts; a value the prefix already has is kept. Set here rather than
 * by the launcher script: one more program in the script delays the trainer
 * enough that a game it must precede starts first. */
static void prefer_software_wpf(void)
{
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Avalon.Graphics", 0, NULL, 0,
                        KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &key, NULL) != ERROR_SUCCESS) return;
    if (RegQueryValueExW(key, L"DisableHWAcceleration", NULL, NULL, NULL, NULL) == ERROR_FILE_NOT_FOUND) {
        DWORD on = 1;
        LONG result = RegSetValueExW(key, L"DisableHWAcceleration", 0, REG_DWORD, (const BYTE *)&on, sizeof(on));
        log_line(L"%ls WPF software drawing for this prefix", result == ERROR_SUCCESS ? L"chose" : L"could not choose");
    }
    RegCloseKey(key);
}

/* The bridge in Cheat Engine opens the table by the path in GCM_TABLE, read as
 * ANSI. The script's short path keeps a long file name as it is, which is lost
 * outside the system's code page, so the file's own 8.3 name is used instead. */
static void shorten_table(void)
{
    WCHAR table[MAX_PATH], shorter[MAX_PATH];
    if (!environment_path(L"GCM_TABLE", table)) return;
    const WCHAR *c = table;
    while (*c && *c < 128) c++;
    if (!*c) return;
    DWORD length = GetShortPathNameW(table, shorter, ARRAYSIZE(shorter));
    if (length && length < ARRAYSIZE(shorter)) SetEnvironmentVariableW(L"GCM_TABLE", shorter);
    else log_line(L"no short name for %ls: error %lu", table, GetLastError());
}

int main(void)
{
    init_log();
    int count = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (argv && count == 4 && lstrcmpW(argv[1], L"--watch") == 0) return watch(argv[2], argv[3]);
    const WCHAR *path, *argument;
    WCHAR remembered[MAX_PATH], i386[MAX_PATH], table[MAX_PATH];
    BOOL ce;
    if (argv && count == 2 && lstrcmpW(argv[1], L"--ce-i386") == 0) {
        /* Sent by the bridge in the 64-bit Cheat Engine once it is attached to a
         * 32-bit game. Cheat Engine and its table come from the variables the
         * first start left in that Cheat Engine's environment, still UTF-16:
         * nothing else holds a path in another language without loss. */
        if (!environment_path(CE_PATH_VARIABLE, remembered)
            || !ce_executable(remembered, L"cheatengine-i386.exe", i386)) {
            log_line(L"cannot find the 32-bit Cheat Engine executable for --ce-i386");
            return 1;
        }
        ce = TRUE;
        path = i386;
        argument = environment_path(CE_TABLE_VARIABLE, table) ? table : NULL;
    } else {
        ce = argv && count >= 2 && lstrcmpW(argv[1], L"--ce") == 0;
        int first = ce ? 2 : 1;
        if (!argv || count < first + 1 || count > first + 2) {
            log_line(L"expected one program and at most one argument, got %d arguments", argv ? count - 1 : 0);
            return 1;
        }
        path = argv[first];
        argument = count == first + 2 ? argv[first + 1] : NULL;
    }
    if (ce) {
        /* Inherited by Cheat Engine, and from it by the starter it runs for --ce-i386. */
        SetEnvironmentVariableW(CE_PATH_VARIABLE, path);
        SetEnvironmentVariableW(CE_TABLE_VARIABLE, argument);
        shorten_table();
    }
    /* The bridge restarts a 32-bit game's Cheat Engine as cheatengine-i386.exe:
     * that build keeps its own path, and the 64-bit context adapter is not for it. */
    BOOL adapt = ce && arm64_wine() && lstrcmpiW(file_name(path), L"cheatengine-i386.exe") != 0;
    WCHAR engine[MAX_PATH];
    if (adapt) {
        if (!ce_executable(path, L"cheatengine-x86_64.exe", engine)) {
            log_line(L"cannot find the 64-bit Cheat Engine executable beside %ls", path);
            return 1;
        }
        path = engine;
    }
    size_t length = lstrlenW(path);
    size_t extra = argument ? lstrlenW(argument) + 3 : 0;
    /* The command line is the quoted path, then the quoted argument; the working directory is the program's folder. */
    WCHAR *command = HeapAlloc(GetProcessHeap(), 0, (length + 3 + extra) * sizeof(WCHAR));
    WCHAR *folder = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
    if (!command || !folder) return 1;
    command[0] = L'"';
    lstrcpyW(command + 1, path);
    command[length + 1] = L'"';
    command[length + 2] = 0;
    if (argument) {
        lstrcatW(command, L" \"");
        lstrcatW(command, argument);
        lstrcatW(command, L"\"");
    }
    lstrcpyW(folder, path);
    WCHAR *slash = folder + length;
    while (slash > folder && *slash != L'\\' && *slash != L'/') slash--;
    if (slash > folder) *slash = 0;

    if (ce) clear_stale_names();
    if (!ce) {
        clear_stale_trainer_records();
        prefer_software_wpf();
        /* Wine then hands the trainer zeroed memory. FLiNG's Resident Evil 2 trainer uses
         * some it never set and crashes (0xc0000005) once the game runs. */
        SetEnvironmentVariableW(L"WINE_HEAP_ZERO_MEMORY", L"1");
    }

    /* Under FEX on ARM, a library that arrives while the trainer loads .NET can leave two of its
     * threads waiting for each other, and its window never opens. There it is loaded first. */
    BOOL early = !ce && arm64_wine(), prepared = FALSE;
    STARTUPINFOW startup;
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION started;
    /* About one start in a hundred under FEX, a program hangs for good while it loads its library: it is ended and started anew. */
    int attempt = 1;
again:;
    DWORD patience = attempt < START_ATTEMPTS ? LOAD_PATIENCE : LAST_PATIENCE;
    if (!CreateProcessW(path, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE | (adapt || early ? CREATE_SUSPENDED : 0), NULL,
                        slash > folder ? folder : NULL, &startup, &started)) {
        DWORD error = GetLastError();
        log_line(L"could not start %ls: error %lu", path, error);
        event(L"failed", 0, file_name(path), L"%lu", error);
        return 1;
    }
    event(L"started", started.dwProcessId, file_name(path), L"%ls", ce ? L"ce" : L"");
    LONG status = make_system(started.hProcess);
    log_line(L"started %ls%ls%ls as pid %lu (system process: %ls)", path, argument ? L" with " : L"",
             argument ? argument : L"", started.dwProcessId,
             status == 0 ? L"yes" : status == -1 ? L"not supported" : L"failed");
    log_machine(started.hProcess, started.dwProcessId);
    BOOL stuck = FALSE;
    if (adapt) {
        stuck = !load_ce_context(started.hProcess, started.dwProcessId, patience) || ResumeThread(started.hThread) == (DWORD)-1;
    } else {
        /* First: the watcher may have to hold the game, which Proton starts soon. */
        start_watcher(started.hProcess, started.dwProcessId, path);
    }
    if (early) {
        prepared = lengthen_pipe_waits(started.hProcess, started.dwProcessId, path, TRUE, patience, &stuck);
        if (!stuck) ResumeThread(started.hThread);
    }
    if (stuck) {
        TerminateProcess(started.hProcess, 1);
        WaitForSingleObject(started.hProcess, 2000);
        CloseHandle(started.hThread);
        CloseHandle(started.hProcess);
        if (attempt++ < START_ATTEMPTS) {
            log_line(L"%ls hung while it loaded, started again (attempt %d)", file_name(path), attempt);
            goto again;
        }
        event(L"failed", 0, file_name(path), L"%lu", (DWORD)WAIT_TIMEOUT);
        /* Not 1: without its library it would only hang again, so the script must not start it on its own. */
        return GAVE_UP;
    }
    if (adapt) start_watcher(started.hProcess, started.dwProcessId, path);
    if (!ce && !prepared) lengthen_pipe_waits(started.hProcess, started.dwProcessId, path, FALSE, LAST_PATIENCE, &stuck);
    CloseHandle(started.hThread);
    CloseHandle(started.hProcess);
    return 0;
}
