/* The library the starter loads into trainers, with stand-ins for the Windows
 * functions it wraps. Run by do-not-break.test.mjs. */
#define NOTICE_NEEDED() TRUE /* as on ARM */
#include "../../native/gcm_pipewait.c"
#include <stdio.h>

#define CHECK(what, condition) do { if (condition) printf("ok %s\n", what); else { printf("not ok %s (line %d)\n", what, __LINE__); failed = 1; } } while (0)
static int failed, calls;

static DWORD WINAPI waits_forever(DWORD count, const HANDLE *handles, DWORD timeout, DWORD mask, DWORD flags)
{
    (void)count; (void)handles; (void)timeout; (void)mask; (void)flags;
    calls++;
    return 77;
}

static BOOL WINAPI no_pipe_yet(LPCWSTR name, DWORD timeout)
{
    (void)name; (void)timeout;
    SetLastError(ERROR_FILE_NOT_FOUND);
    return ++calls >= 5;
}

static BYTE *page;
static BOOL WINAPI refusing_write(HANDLE process, LPVOID address, LPCVOID buffer, SIZE_T size, SIZE_T *written)
{
    MEMORY_BASIC_INFORMATION info;
    VirtualQuery(address, &info, sizeof(info));
    if (!(info.Protect & WRITABLE)) { SetLastError(ERROR_NOACCESS); return FALSE; }
    return WriteProcessMemory(process, address, buffer, size, written);
}

static LONG NTAPI refusing_nt_write(HANDLE process, PVOID address, const void *buffer, SIZE_T size, SIZE_T *written)
{
    return refusing_write(process, address, buffer, size, written) ? 0 : (LONG)0xC0000005;
}

/* What a trainer gets from GetProcAddress, which is how it reaches these functions. */
static BOOL replaced(const char *library, const char *name)
{
    HMODULE module = GetModuleHandleA(library);
    return lookup(module, name) != GetProcAddress(module, name);
}

static DWORD asked;
static HANDLE WINAPI recording_open(DWORD access, BOOL inherit, DWORD pid)
{
    (void)inherit; (void)pid;
    asked = access;
    return (HANDLE)1;
}

/* Whether the other program hears of what is done with this handle. */
static BOOL heard(HANDLE process)
{
    typedef LONG(NTAPI *query_object)(HANDLE, int, void *, ULONG, ULONG *);
    query_object query = (query_object)(void (*)(void))GetProcAddress(GetModuleHandleA("ntdll"), "NtQueryObject");
    DWORD basic[14] = {0}; /* the second is the access granted */
    return query(process, 0, basic, sizeof(basic), NULL) < 0 || (basic[1] & PROCESS_DUP_HANDLE);
}

static ULONG_PTR free_from;
static int heard_calls;
static LPVOID WINAPI mostly_taken(HANDLE process, LPVOID address, SIZE_T size, DWORD type, DWORD protect)
{
    (void)size; (void)type; (void)protect;
    calls++;
    heard_calls += heard(process);
    if ((ULONG_PTR)address >= free_from) return address;
    SetLastError(ERROR_INVALID_ADDRESS);
    return NULL;
}

static HANDLE WINAPI partial_snapshot(DWORD flags, DWORD pid)
{
    (void)flags; (void)pid;
    SetLastError(ERROR_PARTIAL_COPY);
    return INVALID_HANDLE_VALUE;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    MSG message;
    PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE);
    original_msg_wait = waits_forever;
    DWORD all = QS_ALLINPUT | 0x2000 /* QS_EVENT, which .NET passes */;
    BOOL empty = prompt_msg_wait(0, NULL, 0, all, MWMO_INPUTAVAILABLE) == WAIT_TIMEOUT;
    PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0);
    BOOL waiting = prompt_msg_wait(0, NULL, 0, all, MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0;
    CHECK("input check: a question without a wait never reaches Wine", empty && waiting && !calls);
    CHECK("input check: a real wait is not changed", prompt_msg_wait(0, NULL, 5, all, 0) == 77 && calls == 1);

    calls = 0;
    original_wait = no_pipe_yet;
    CHECK("pipe wait: a short wait goes on until the pipe is there", patient_wait(L"x", 10) && calls == 5);

    page = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READ);
    original_write = refusing_write;
    BYTE code = 0x90;
    SIZE_T written = 0;
    CHECK("code write: read-only code is made writable", unlocking_write(GetCurrentProcess(), page, &code, 1, &written) && page[0] == 0x90);

    DWORD before;
    VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &before);
    original_nt_write = refusing_nt_write;
    code = 0x91;
    CHECK("code write: NtWriteVirtualMemory too", unlocking_nt_write(GetCurrentProcess(), page, &code, 1, &written) >= 0 && page[0] == 0x91);

    original_open = recording_open;
    notifying_open(PROCESS_VM_WRITE, FALSE, 4);
    BOOL added = asked & PROCESS_DUP_HANDLE;
    notifying_open(PROCESS_QUERY_INFORMATION, FALSE, 4);
    CHECK("process rights: only a program that changes memory gets the extra right", added && !(asked & PROCESS_DUP_HANDLE));

    calls = 0;
    original_alloc = mostly_taken;
    ULONG_PTR code_at = 0x140000000ull;
    free_from = code_at + 0x40000000ull; /* 16384 steps of 64 KB away */
    HANDLE game = OpenProcess(PROCESS_ALL_ACCESS, FALSE, GetCurrentProcessId());
    near_alloc(game, (LPVOID)code_at, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    LPVOID cave = near_alloc(game, (LPVOID)(code_at + 0x1000), 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    CHECK("code cave: found within reach, in few steps", cave && (ULONG_PTR)cave - code_at < NEAR_REACH && calls < 3000);
    CHECK("code cave: the game hears of the one request that fits, not of the search", heard(game) && calls > 1000 && heard_calls == 1);

    original_snapshot = partial_snapshot;
    original_first_w = Module32FirstW;
    original_next_w = Module32NextW;
    original_close = CloseHandle;
    HANDLE list = listing_snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    MODULEENTRY32W entry = {.dwSize = sizeof(entry)};
    BOOL found = list != INVALID_HANDLE_VALUE && first_module_w(list, &entry) && entry.modBaseAddr == (BYTE *)GetModuleHandleW(NULL);
    CHECK("module list: a 32-bit game's modules are listed all the same", found && next_module_w(list, &entry) && closing_handle(list));

    original_lookup = GetProcAddress;
    CHECK("functions looked up at run time are the changed ones", replaced("kernel32", "WriteProcessMemory") && replaced("ntdll", "NtWriteVirtualMemory")
          && replaced("kernel32", "VirtualAllocEx") && replaced("kernel32", "OpenProcess") && replaced("kernel32", "CreateToolhelp32Snapshot")
          && !replaced("kernel32", "Sleep"));

    /* As Free Pascal has it: a block of a few KB from the process heap in a slot of the thread. */
    DWORD variables = TlsAlloc(), runtime = TlsAlloc(), number = TlsAlloc();
    TlsSetValue(variables, LocalAlloc(LPTR, 0x1312));
    TlsSetValue(runtime, HeapAlloc(GetProcessHeap(), 0, 0x5b0));
    TlsSetValue(number, (void *)0x1230);
    original_write = NULL;
    BOOL attached = DllMain(GetModuleHandleW(NULL), DLL_PROCESS_ATTACH, NULL);
    CHECK("loading thread: Free Pascal does not notice its end, others keep what is theirs",
          !TlsGetValue(variables) && TlsGetValue(runtime) && TlsGetValue(number) == (void *)0x1230);
    /* volatile: the compiler takes two functions for different ones without looking. */
    void *volatile imported = (void *)WriteProcessMemory, *volatile outer = (void *)unlocking_write;
    void *volatile next = (void *)original_write, *volatile inner = (void *)noticed_write;
    CHECK("changed code: both fixes for writes are in the trainer's own import, the notice inside", attached && imported == outer && next == inner);
    return failed;
}
