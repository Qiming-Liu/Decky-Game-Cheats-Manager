/*
 * Helps FLiNG trainers run under Wine: under FEX on ARM, and against 32-bit
 * games. The starter loads this library into a 64-bit program that imports
 * WaitNamedPipeW; it changes only that program's own imports, the function
 * addresses it keeps, and one import of its user32, in memory.
 *
 * Pipe waits: FLiNG trainers start their window as a separate .NET part and
 * wait for it with WaitNamedPipeW, 10 ms at a time, a fixed number of times
 * (about 11 seconds in all). Where the window starts slowly, as under FEX,
 * the trainer gives up and exits before the window ever shows. A short wait
 * that finds no pipe now keeps waiting, up to SCALE times as long, and
 * returns as soon as the pipe is there.
 *
 * Code writes: FEX keeps game code it has translated read-only, so a cheat
 * that patches code fails with ERROR_NOACCESS and the trainer reports a
 * memory write error. A write that fails on a page that is not writable now
 * makes that range writable, writes again and flushes the instruction cache,
 * so FEX translates the new code. Trainers look the write functions up with
 * GetProcAddress at run time, so that import is replaced too. A write that
 * succeeds the first time, as everywhere but under FEX, is not changed.
 *
 * Code caves: a 64-bit cheat jumps from the game's code to its own, which
 * has to sit within 2 GB of it. The trainer asks for memory one page after
 * another, starting at the code, until an address is free. FEX reserves most
 * of that space for itself, unseen by Wine, so each of up to half a million
 * requests fails and the trainer stays "initializing" for many minutes. Once
 * a second request in such a row fails, the search is done here in far fewer
 * steps and the trainer gets the address found. Under FEX every address is tried
 * with a handle the game does not hear about, and only a free one is asked for
 * with the trainer's own. Wine sends the game two words about each request, also
 * one that fails, and has room for some 400: once it is full, the second word of
 * a request can get lost, and FEX keeps the whole game waiting for it for ever.
 *
 * Process rights: Wine tells the emulator in the game about memory another
 * process allocates, protects or writes there, and to reach it needs the
 * right to copy the game's handles. Trainers open the game without it, so
 * FEX never hears of a new cave, refuses to run it, and the game crashes on
 * its first jump into one. The game is opened with that right as well.
 *
 * Module lists: a trainer finds the game's code through a Toolhelp module
 * snapshot. Asked by a 64-bit program about a 32-bit game, Wine fails that
 * snapshot with ERROR_PARTIAL_COPY, so the trainer searches an empty range
 * and reports "Address not found". Wine does list the same modules through
 * EnumProcessModulesEx; when the snapshot fails that way, the modules come
 * from there instead. A snapshot that works is not changed.
 *
 * Input checks: on losing the focus, the window of newer FLiNG trainers asks
 * whether input is waiting, through MsgWaitForMultipleObjectsEx with nothing
 * to wait for and no time to wait. In Game Mode, Wine 11 never answers that
 * while it handles the loss of focus, so after a switch to the game the
 * trainer hangs at full CPU load. That question is now answered from the
 * state of the message queue. A call that waits for anything is not changed.
 *
 * Changed code: under FEX a game goes on with its old code after a cheat has
 * changed it, until the game itself asks for the new one (gcm_code_notice.h).
 *
 * Nothing else is touched. A program with none of these imports gets nothing
 * patched, and the library unloads.
 */
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <stddef.h>
#include <string.h>
#include "gcm_code_notice.h"

#define SCALE 20
#define SHORT_WAIT_MS 1000
#define WRITABLE (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)
/* Rights with which a program changes another one's memory. */
#define MEMORY_RIGHTS (PROCESS_VM_OPERATION | PROCESS_VM_WRITE)
/* How far a jump with a 32-bit offset reaches, less a margin for the cave itself. */
#define NEAR_REACH 0x7FF00000ull
/* Requests this close to the one before belong to the same search. */
#define SEARCH_STEP 0x10000
#define GRANULARITY 0x10000ull
#define MEGABYTE 0x100000ull
/* Addresses tried at each end of a region Wine has free, and regions looked at. */
#define EDGE_SLOTS 4
#define REGION_LIMIT 4096

typedef BOOL(WINAPI *wait_named_pipe)(LPCWSTR, DWORD);
typedef LPVOID(WINAPI *virtual_alloc_ex)(HANDLE, LPVOID, SIZE_T, DWORD, DWORD);
typedef HANDLE(WINAPI *open_process)(DWORD, BOOL, DWORD);
typedef FARPROC(WINAPI *get_proc_address)(HMODULE, LPCSTR);
typedef BOOL(WINAPI *write_process_memory)(HANDLE, LPVOID, LPCVOID, SIZE_T, SIZE_T *);
typedef LONG(NTAPI *nt_write_virtual_memory)(HANDLE, PVOID, const void *, SIZE_T, SIZE_T *);

static wait_named_pipe original_wait;
static get_proc_address original_lookup;
static write_process_memory original_write;
static nt_write_virtual_memory original_nt_write;
static virtual_alloc_ex original_alloc;
static open_process original_open;

/* The trainer's current page-by-page search for free memory near some code. */
static SRWLOCK search_lock = SRWLOCK_INIT;
static HANDLE search_process;
static ULONG_PTR search_start, search_last;
static BOOL search_failed;


static BOOL WINAPI patient_wait(LPCWSTR name, DWORD timeout)
{
    if (timeout == 0 || timeout > SHORT_WAIT_MS) return original_wait(name, timeout);
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeout * SCALE;
    for (;;) {
        if (original_wait(name, timeout)) return TRUE;
        DWORD error = GetLastError();
        /* No pipe yet (2) or the wait timed out (121): try again until the longer deadline. */
        if ((error != ERROR_FILE_NOT_FOUND && error != ERROR_SEM_TIMEOUT) || GetTickCount64() >= deadline) {
            SetLastError(error);
            return FALSE;
        }
        /* A missing pipe can fail at once; keep the pace of the original wait. */
        Sleep(timeout);
    }
}

/* Makes a range of another process writable when it is not; FALSE when it was already writable or that failed. */
static BOOL make_writable(HANDLE process, LPVOID address, SIZE_T size)
{
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQueryEx(process, address, &info, sizeof(info)) || info.State != MEM_COMMIT) return FALSE;
    if (info.Protect & WRITABLE) return FALSE;
    DWORD previous;
    return VirtualProtectEx(process, address, size, PAGE_EXECUTE_READWRITE, &previous);
}

static BOOL WINAPI unlocking_write(HANDLE process, LPVOID address, LPCVOID buffer, SIZE_T size, SIZE_T *written)
{
    if (original_write(process, address, buffer, size, written)) return TRUE;
    DWORD error = GetLastError();
    if (error != ERROR_NOACCESS || !make_writable(process, address, size)) {
        SetLastError(error);
        return FALSE;
    }
    if (!original_write(process, address, buffer, size, written)) return FALSE;
    FlushInstructionCache(process, address, size);
    return TRUE;
}

static LONG NTAPI unlocking_nt_write(HANDLE process, PVOID address, const void *buffer, SIZE_T size, SIZE_T *written)
{
    LONG status = original_nt_write(process, address, buffer, size, written);
    if (status >= 0 || !make_writable(process, address, size)) return status;
    status = original_nt_write(process, address, buffer, size, written);
    if (status >= 0) FlushInstructionCache(process, address, size);
    return status;
}

/*
 * Opens another process with the right to copy its handles as well, when its memory is going to be changed.
 * Wine needs that right to reach the emulator in the other process; without it FEX never hears of the change.
 */
static HANDLE WINAPI notifying_open(DWORD access, BOOL inherit, DWORD pid)
{
    if ((access & MEMORY_RIGHTS) && !(access & PROCESS_DUP_HANDLE)) {
        HANDLE process = original_open(access | PROCESS_DUP_HANDLE, inherit, pid);
        if (process) return process;
    }
    return original_open(access, inherit, pid);
}

/* The same process without the right notifying_open adds, for requests the game must not hear about; NULL when that fails. */
static HANDLE quiet_handle(HANDLE process)
{
    HANDLE quiet = NULL, self = GetCurrentProcess();
    return DuplicateHandle(self, process, self, &quiet, PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION, FALSE, 0) ? quiet : NULL;
}

/* Requests memory at an address; with a quiet handle, in the trainer's name only once the address proved free. */
static LPVOID claim(HANDLE process, HANDLE quiet, LPVOID address, SIZE_T size, DWORD type, DWORD protect)
{
    if (quiet) {
        LPVOID memory = original_alloc(quiet, address, size, type, protect);
        if (!memory) return NULL;
        VirtualFreeEx(quiet, memory, 0, MEM_RELEASE);
    }
    return original_alloc(process, address, size, type, protect);
}

/* One request of the search, at an address within reach of where it started; NULL when that is taken or too far. */
static LPVOID try_near(HANDLE process, HANDLE quiet, ULONG_PTR candidate, SIZE_T size, DWORD type, DWORD protect)
{
    ULONG_PTR distance = candidate > search_start ? candidate + size - search_start : search_start - candidate;
    if (distance >= NEAR_REACH) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return NULL;
    }
    return claim(process, quiet, (LPVOID)candidate, size, type, protect);
}

/*
 * Looks for free memory beyond `wanted`, up or down as the trainer was going, no further than a jump reaches
 * from where its search started. First every megabyte, which finds a large gap in a second or two; then the
 * ends of the regions Wine has free, where the gaps between the game's own libraries are; then every address
 * that can be reserved at all.
 */
static LPVOID search_near(HANDLE process, HANDLE quiet, ULONG_PTR wanted, BOOL upward, SIZE_T size, DWORD type, DWORD protect)
{
    LPVOID found;
    for (ULONG_PTR distance = MEGABYTE; distance < NEAR_REACH && (upward || distance <= wanted); distance += MEGABYTE) {
        ULONG_PTR candidate = (upward ? wanted + distance : wanted - distance) & ~(MEGABYTE - 1);
        if ((found = try_near(process, quiet, candidate, size, type, protect))) return found;
        if (GetLastError() != ERROR_INVALID_ADDRESS) return NULL;
    }
    ULONG_PTR cursor = wanted;
    for (int regions = 0; regions < REGION_LIMIT; regions++) {
        MEMORY_BASIC_INFORMATION info;
        if (!upward && !cursor) break;
        if (!VirtualQueryEx(process, (LPCVOID)(upward ? cursor : cursor - 1), &info, sizeof(info))) break;
        ULONG_PTR base = (ULONG_PTR)info.BaseAddress, end = base + info.RegionSize;
        if (info.State == MEM_FREE && end - base >= GRANULARITY) {
            ULONG_PTR low = (base + GRANULARITY - 1) & ~(GRANULARITY - 1), high = (end - size) & ~(GRANULARITY - 1);
            for (int slot = 0; slot < EDGE_SLOTS; slot++) {
                ULONG_PTR offset = slot * GRANULARITY;
                if (low + offset <= high && (found = try_near(process, quiet, low + offset, size, type, protect))) return found;
                if (high >= low + offset && (found = try_near(process, quiet, high - offset, size, type, protect))) return found;
            }
        }
        if ((upward ? end - search_start : search_start - base) >= NEAR_REACH || end <= base) break;
        cursor = upward ? end : base;
    }
    for (ULONG_PTR distance = GRANULARITY; distance < NEAR_REACH && (upward || distance <= wanted); distance += GRANULARITY) {
        ULONG_PTR candidate = (upward ? wanted + distance : wanted - distance) & ~(GRANULARITY - 1);
        if ((found = try_near(process, quiet, candidate, size, type, protect))) return found;
        if (GetLastError() != ERROR_INVALID_ADDRESS) return NULL;
    }
    return NULL;
}

static LPVOID WINAPI near_alloc(HANDLE process, LPVOID address, SIZE_T size, DWORD type, DWORD protect)
{
    HANDLE quiet = address && (type & MEM_RESERVE) && NOTICE_NEEDED() ? quiet_handle(process) : NULL;
    LPVOID memory = claim(process, quiet, address, size, type, protect);
    DWORD error = GetLastError();
    if (memory || !address || !(type & MEM_RESERVE) || error != ERROR_INVALID_ADDRESS) {
        if (quiet) CloseHandle(quiet);
        SetLastError(error);
        return memory;
    }
    /* The address is taken. A request a step from the last one that failed continues that search. */
    ULONG_PTR wanted = (ULONG_PTR)address;
    AcquireSRWLockExclusive(&search_lock);
    BOOL upward = wanted > search_last;
    ULONG_PTR step = upward ? wanted - search_last : search_last - wanted;
    BOOL continues = process == search_process && step && step <= SEARCH_STEP;
    search_process = process;
    search_last = wanted;
    if (!continues) {
        search_start = wanted;
        search_failed = FALSE;
    } else if (!search_failed) {
        memory = search_near(process, quiet, wanted, upward, size, type, protect);
        /* Found: the search is over. Not found: let the trainer finish its own without repeating this one. */
        if (memory) search_process = NULL;
        else search_failed = TRUE;
    }
    ReleaseSRWLockExclusive(&search_lock);
    if (quiet) CloseHandle(quiet);
    SetLastError(memory ? ERROR_SUCCESS : error);
    return memory;
}

typedef HANDLE(WINAPI *create_snapshot)(DWORD, DWORD);
typedef BOOL(WINAPI *module_walk_w)(HANDLE, MODULEENTRY32W *);
typedef BOOL(WINAPI *module_walk_a)(HANDLE, MODULEENTRY32 *);
typedef BOOL(WINAPI *close_handle)(HANDLE);

static create_snapshot original_snapshot;
static module_walk_w original_first_w, original_next_w;
static module_walk_a original_first_a, original_next_a;
static close_handle original_close;

#define MODULE_FLAGS (TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32)
#define LISTS 16
#define MODULE_LIMIT 1024

/* A module list made here, served through the snapshot handle the trainer got. */
struct module_list {
    HANDLE handle;
    MODULEENTRY32W *modules;
    int count, next;
};
static struct module_list lists[LISTS];
static SRWLOCK list_lock = SRWLOCK_INIT;

/* The process's modules as Toolhelp entries; the count, or -1. */
static int list_modules(DWORD pid, MODULEENTRY32W **result)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process) return -1;
    HMODULE *handles = HeapAlloc(GetProcessHeap(), 0, MODULE_LIMIT * sizeof(HMODULE));
    MODULEENTRY32W *modules = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MODULE_LIMIT * sizeof(MODULEENTRY32W));
    DWORD needed = 0;
    int count = -1;
    if (handles && modules && K32EnumProcessModulesEx(process, handles, MODULE_LIMIT * sizeof(HMODULE), &needed, LIST_MODULES_ALL)) {
        count = 0;
        for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < MODULE_LIMIT; i++) {
            MODULEINFO info;
            if (!K32GetModuleInformation(process, handles[i], &info, sizeof(info))) continue;
            MODULEENTRY32W *entry = &modules[count++];
            entry->dwSize = sizeof(*entry);
            entry->th32ModuleID = 1;
            entry->th32ProcessID = pid;
            entry->GlblcntUsage = entry->ProccntUsage = 0xFFFF;
            entry->modBaseAddr = info.lpBaseOfDll;
            entry->modBaseSize = info.SizeOfImage;
            entry->hModule = handles[i];
            K32GetModuleBaseNameW(process, handles[i], entry->szModule, MAX_MODULE_NAME32 + 1);
            K32GetModuleFileNameExW(process, handles[i], entry->szExePath, MAX_PATH);
        }
    }
    CloseHandle(process);
    if (handles) HeapFree(GetProcessHeap(), 0, handles);
    if (count < 0 && modules) HeapFree(GetProcessHeap(), 0, modules);
    *result = count < 0 ? NULL : modules;
    return count;
}

static HANDLE WINAPI listing_snapshot(DWORD flags, DWORD pid)
{
    HANDLE snapshot = original_snapshot(flags, pid);
    if (snapshot != INVALID_HANDLE_VALUE || !(flags & MODULE_FLAGS)) return snapshot;
    DWORD error = GetLastError();
    MODULEENTRY32W *modules;
    int count = error == ERROR_PARTIAL_COPY ? list_modules(pid ? pid : GetCurrentProcessId(), &modules) : -1;
    if (count < 0) {
        SetLastError(error);
        return INVALID_HANDLE_VALUE;
    }
    /* What else was asked for (processes, threads) still comes from a real snapshot. */
    DWORD rest = flags & ~(DWORD)MODULE_FLAGS & ~(DWORD)TH32CS_INHERIT;
    snapshot = rest ? original_snapshot(flags & ~(DWORD)MODULE_FLAGS, pid) : CreateEventW(NULL, TRUE, FALSE, NULL);
    struct module_list *slot = NULL;
    AcquireSRWLockExclusive(&list_lock);
    for (int i = 0; i < LISTS && snapshot && snapshot != INVALID_HANDLE_VALUE; i++)
        if (!lists[i].handle) {
            slot = &lists[i];
            slot->handle = snapshot;
            slot->modules = modules;
            slot->count = count;
            slot->next = 0;
            break;
        }
    ReleaseSRWLockExclusive(&list_lock);
    if (!slot) {
        HeapFree(GetProcessHeap(), 0, modules);
        if (snapshot && snapshot != INVALID_HANDLE_VALUE) original_close(snapshot);
        SetLastError(error);
        return INVALID_HANDLE_VALUE;
    }
    SetLastError(ERROR_SUCCESS);
    return snapshot;
}

/* The next entry of a list made here: 1 found, 0 at the end, -1 when the handle is not one of these lists. */
static int walk(HANDLE snapshot, BOOL first, MODULEENTRY32W *entry)
{
    int found = -1;
    AcquireSRWLockExclusive(&list_lock);
    for (int i = 0; i < LISTS; i++) {
        struct module_list *list = &lists[i];
        if (!list->handle || list->handle != snapshot) continue;
        if (first) list->next = 0;
        found = list->next < list->count;
        if (found) *entry = list->modules[list->next++];
        break;
    }
    ReleaseSRWLockExclusive(&list_lock);
    if (found == 0) SetLastError(ERROR_NO_MORE_FILES);
    return found;
}

static BOOL walk_w(HANDLE snapshot, MODULEENTRY32W *entry, BOOL first)
{
    if (!entry || entry->dwSize < sizeof(*entry)) return (first ? original_first_w : original_next_w)(snapshot, entry);
    MODULEENTRY32W found;
    int result = walk(snapshot, first, &found);
    if (result < 0) return (first ? original_first_w : original_next_w)(snapshot, entry);
    if (result) *entry = found;
    return result;
}

static BOOL walk_a(HANDLE snapshot, MODULEENTRY32 *entry, BOOL first)
{
    if (!entry || entry->dwSize < sizeof(*entry)) return (first ? original_first_a : original_next_a)(snapshot, entry);
    MODULEENTRY32W found;
    int result = walk(snapshot, first, &found);
    if (result < 0) return (first ? original_first_a : original_next_a)(snapshot, entry);
    if (!result) return FALSE;
    DWORD size = entry->dwSize;
    memcpy(entry, &found, offsetof(MODULEENTRY32, szModule));
    entry->dwSize = size;
    WideCharToMultiByte(CP_ACP, 0, found.szModule, -1, entry->szModule, sizeof(entry->szModule), NULL, NULL);
    WideCharToMultiByte(CP_ACP, 0, found.szExePath, -1, entry->szExePath, sizeof(entry->szExePath), NULL, NULL);
    return TRUE;
}

static BOOL WINAPI first_module_w(HANDLE snapshot, MODULEENTRY32W *entry) { return walk_w(snapshot, entry, TRUE); }
static BOOL WINAPI next_module_w(HANDLE snapshot, MODULEENTRY32W *entry) { return walk_w(snapshot, entry, FALSE); }
static BOOL WINAPI first_module_a(HANDLE snapshot, MODULEENTRY32 *entry) { return walk_a(snapshot, entry, TRUE); }
static BOOL WINAPI next_module_a(HANDLE snapshot, MODULEENTRY32 *entry) { return walk_a(snapshot, entry, FALSE); }

/* Closing a snapshot made here also drops its list. */
static BOOL WINAPI closing_handle(HANDLE handle)
{
    AcquireSRWLockExclusive(&list_lock);
    for (int i = 0; i < LISTS; i++)
        if (lists[i].handle && lists[i].handle == handle) {
            HeapFree(GetProcessHeap(), 0, lists[i].modules);
            lists[i].handle = NULL;
            lists[i].modules = NULL;
        }
    ReleaseSRWLockExclusive(&list_lock);
    return original_close(handle);
}

/* A replacement for a module function, keeping the real one; NULL for other names. */
static FARPROC replace_snapshot_function(LPCSTR name, FARPROC found)
{
    static const struct { const char *name; void **original; void *replacement; } table[] = {
        {"CreateToolhelp32Snapshot", (void **)&original_snapshot, (void *)listing_snapshot},
        {"Module32FirstW", (void **)&original_first_w, (void *)first_module_w},
        {"Module32NextW", (void **)&original_next_w, (void *)next_module_w},
        {"Module32First", (void **)&original_first_a, (void *)first_module_a},
        {"Module32Next", (void **)&original_next_a, (void *)next_module_a},
        {"CloseHandle", (void **)&original_close, (void *)closing_handle},
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
        if (!strcmp(name, table[i].name)) {
            if (!*table[i].original) *table[i].original = (void *)found;
            return (FARPROC)table[i].replacement;
        }
    return NULL;
}

/* Hands out this library's functions in place of the real ones; every other lookup is unchanged. */
static FARPROC WINAPI lookup(HMODULE module, LPCSTR name)
{
    FARPROC found = original_lookup(module, name);
    if (!found || (ULONG_PTR)name < 0x10000) return found;
    FARPROC replacement = replace_snapshot_function(name, found);
    if (replacement) return replacement;
    if (!strcmp(name, "OpenProcess")) {
        original_open = (open_process)(void (*)(void))found;
        return (FARPROC)(void (*)(void))notifying_open;
    }
    if (!strcmp(name, "VirtualAllocEx")) {
        original_alloc = (virtual_alloc_ex)(void (*)(void))found;
        return (FARPROC)(void (*)(void))near_alloc;
    }
    if (!strcmp(name, "WriteProcessMemory")) {
        original_write = (write_process_memory)(void (*)(void))found;
        return (FARPROC)(void (*)(void))unlocking_write;
    }
    if (!strcmp(name, "NtWriteVirtualMemory")) {
        original_nt_write = (nt_write_virtual_memory)(void (*)(void))found;
        return (FARPROC)(void (*)(void))unlocking_nt_write;
    }
    return found;
}

typedef DWORD(WINAPI *msg_wait)(DWORD, const HANDLE *, DWORD, DWORD, DWORD);
static msg_wait original_msg_wait;

/* The queue bits GetQueueStatus takes; with any other, such as the QS_EVENT .NET passes, it fails. */
#define QUEUE_BITS (QS_KEY | QS_MOUSE | QS_POSTMESSAGE | QS_TIMER | QS_PAINT | QS_SENDMESSAGE | QS_HOTKEY | \
                    QS_ALLPOSTMESSAGE | QS_RAWINPUT)

static DWORD WINAPI prompt_msg_wait(DWORD count, const HANDLE *handles, DWORD timeout, DWORD mask, DWORD flags)
{
    if (count || timeout) return original_msg_wait(count, handles, timeout, mask, flags);
    DWORD status = GetQueueStatus(mask & QUEUE_BITS);
    /* The high word holds what is in the queue, the low word only what is new since the last look. */
    return ((flags & MWMO_INPUTAVAILABLE) ? HIWORD(status) : LOWORD(status)) ? WAIT_OBJECT_0 : WAIT_TIMEOUT;
}

/* Points the module's imports of a function at a replacement and keeps the first original; returns how many. */
static int patch_imports(HMODULE module, const char *function, void *replacement, void **original)
{
    BYTE *base = (BYTE *)module;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress) return 0;
    int patched = 0;
    for (IMAGE_IMPORT_DESCRIPTOR *entry = (IMAGE_IMPORT_DESCRIPTOR *)(base + imports.VirtualAddress); entry->Name; entry++) {
        if (!entry->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + entry->OriginalFirstThunk);
        IMAGE_THUNK_DATA *slots = (IMAGE_THUNK_DATA *)(base + entry->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *import = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((const char *)import->Name, function) != 0) continue;
            DWORD protection;
            if (!VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &protection)) continue;
            if (!*original) *original = (void *)(ULONG_PTR)slots->u1.Function;
            slots->u1.Function = (ULONG_PTR)replacement;
            VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), protection, &protection);
            patched++;
        }
    }
    return patched;
}

/*
 * Points copies of a function's address the program keeps in its own writable data at a replacement; returns
 * how many. Trainers look some functions up once at start, before the starter loads this library, and keep
 * the address in a variable: neither the import nor the lookup is seen then.
 */
static int patch_stored(HMODULE module, void *real, void *replacement)
{
    BYTE *base = (BYTE *)module;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    int patched = 0;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, section++) {
        if (!(section->Characteristics & IMAGE_SCN_MEM_WRITE) || (section->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        ULONG_PTR *slot = (ULONG_PTR *)(base + section->VirtualAddress);
        SIZE_T count = section->Misc.VirtualSize / sizeof(ULONG_PTR);
        for (SIZE_T j = 0; j < count; j++)
            if (slot[j] == (ULONG_PTR)real) {
                slot[j] = (ULONG_PTR)replacement;
                patched++;
            }
    }
    return patched;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved)
{
    (void)self;
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    HMODULE program = GetModuleHandleW(NULL), kernel = GetModuleHandleW(L"kernel32.dll");
    /* The module functions keep working for handles this library did not make, however they were reached. */
    static const char *const snapshot_functions[] = {
        "CreateToolhelp32Snapshot", "Module32FirstW", "Module32NextW", "Module32First", "Module32Next", "CloseHandle",
    };
    for (size_t i = 0; i < sizeof(snapshot_functions) / sizeof(snapshot_functions[0]); i++) {
        FARPROC real = kernel ? GetProcAddress(kernel, snapshot_functions[i]) : NULL;
        if (!real) return FALSE;
        replace_snapshot_function(snapshot_functions[i], real);
    }
    int patched = 0;
    /* First, so that the replacements below go through it. */
    if (notice_install()) {
        void *original = NULL;
        notice_forget_thread();
        patched += 1 + patch_imports(program, "WriteProcessMemory", (void *)noticed_write, &original);
        patched += patch_imports(program, "NtWriteVirtualMemory", (void *)noticed_nt_write, &original);
    }
    patched += patch_imports(program, "WaitNamedPipeW", (void *)patient_wait, (void **)&original_wait);
    for (size_t i = 0; i < sizeof(snapshot_functions) / sizeof(snapshot_functions[0]); i++) {
        void *original = NULL, *replacement = (void *)replace_snapshot_function(snapshot_functions[i], NULL);
        patched += patch_imports(program, snapshot_functions[i], replacement, &original);
        patched += patch_stored(program, (void *)GetProcAddress(kernel, snapshot_functions[i]), replacement);
    }
    patched += patch_imports(program, "GetProcAddress", (void *)lookup, (void **)&original_lookup);
    patched += patch_imports(program, "WriteProcessMemory", (void *)unlocking_write, (void **)&original_write);
    patched += patch_imports(program, "VirtualAllocEx", (void *)near_alloc, (void **)&original_alloc);
    patched += patch_imports(program, "OpenProcess", (void *)notifying_open, (void **)&original_open);
    HMODULE user = GetModuleHandleW(L"user32.dll");
    if (user) patched += patch_imports(user, "NtUserMsgWaitForMultipleObjectsEx", (void *)prompt_msg_wait, (void **)&original_msg_wait);
    /* Failing the attach unloads the library: the starter logs that nothing was patched. */
    return patched > 0;
}
