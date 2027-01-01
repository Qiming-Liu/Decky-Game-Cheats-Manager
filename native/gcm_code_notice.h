/*
 * Makes changes to a game's code count under FEX on ARM.
 *
 * FEX runs its own translation of the game's code. When another program, a
 * trainer or Cheat Engine, writes to code that already ran, Wine does not tell
 * the FEX in the game: the write succeeds, the cheat shows as on, and the game
 * goes on with the old translation. A flush of the instruction cache only
 * counts when the game itself asks for it. So a small thread waits in the game
 * and does just that for the bytes that changed. One thread that stays, not one
 * for each write: starting them by the hundred, among the other things a
 * trainer asks of the game, now and then left the game's own threads waiting
 * for each other (in 1 of 5 starts of the speed hack, and after some 1500 writes).
 *
 * Only on ARM64 Wine, only for memory the game can run, and only when the
 * bytes are new: values written over and over cost nothing extra. Included by
 * the libraries the starter loads into trainers and into Cheat Engine.
 */
#ifndef GCM_CODE_NOTICE_H
#define GCM_CODE_NOTICE_H
#include <windows.h>
#include <psapi.h>
#include <string.h>

#define NOTICE_RUNNABLE (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)
/* How long a write waits for the game. A paused game does its notices later, and nobody waits again until then. */
#define NOTICE_WAIT_MS 500
#define NOTICE_COMPARE 4096
#define NOTICE_RIGHTS (PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE | SYNCHRONIZE)

typedef BOOL(WINAPI *notice_write)(HANDLE, LPVOID, LPCVOID, SIZE_T, SIZE_T *);
typedef LONG(NTAPI *notice_nt_write)(HANDLE, PVOID, const void *, SIZE_T, SIZE_T *);
typedef LONG(NTAPI *notice_machines)(HANDLE, USHORT *, USHORT *);
typedef LONG(NTAPI *notice_thread)(HANDLE *, ACCESS_MASK, void *, HANDLE, void *, void *, ULONG, SIZE_T, SIZE_T, SIZE_T, void *);

static notice_write notice_original_write;
static notice_nt_write notice_original_nt_write;
static SRWLOCK notice_lock = SRWLOCK_INIT;
/* In the game: what its thread works on, for both kinds of code in fields of 8 bytes. */
#define NOTICE_QUEUE 64
struct notice_block {
    ULONGLONG wait, flush, set, go, done;
    /* Notices written and notices done; both only count up. */
    ULONGLONG head, tail, unused;
    struct { ULONGLONG address, size; } queue[NOTICE_QUEUE];
};
#define NOTICE_BLOCK_AT 512

/* The game told last: trainers and Cheat Engine work on one at a time. */
static struct {
    DWORD pid, head;
    HANDLE process, go, done;
    BYTE *page;
    BOOL narrow, behind;
} notice_game;

/* The thread, with the block as its argument: waits for `go`, flushes everything in the queue, says `done`. */
extern const BYTE notice_code64[], notice_code64_end[], notice_code32[], notice_code32_end[];
__asm__(
    ".text\n"
    "notice_code64:\n"
    "    pushq %rbx\n    pushq %rsi\n    subq $40, %rsp\n    movq %rcx, %rbx\n"
    "1:  movq 24(%rbx), %rcx\n    xorl %edx, %edx\n    xorl %r8d, %r8d\n    call *(%rbx)\n"
    "2:  movl 48(%rbx), %esi\n    cmpl 40(%rbx), %esi\n    je 3f\n"
    "    movl %esi, %eax\n    andl $63, %eax\n    shll $4, %eax\n"
    "    movq 64(%rbx,%rax), %rdx\n    movq 72(%rbx,%rax), %r8\n    movq $-1, %rcx\n    call *8(%rbx)\n"
    "    incl %esi\n    movl %esi, 48(%rbx)\n    jmp 2b\n"
    "3:  movq 32(%rbx), %rcx\n    xorl %edx, %edx\n    call *16(%rbx)\n    jmp 1b\n"
    "notice_code64_end:\n"
    ".code32\n"
    "notice_code32:\n"
    "    pushl %ebx\n    pushl %esi\n    movl 12(%esp), %ebx\n"
    "1:  pushl $0\n    pushl $0\n    pushl 24(%ebx)\n    call *(%ebx)\n"
    "2:  movl 48(%ebx), %esi\n    cmpl 40(%ebx), %esi\n    je 3f\n"
    "    movl %esi, %eax\n    andl $63, %eax\n    shll $4, %eax\n"
    "    pushl 72(%ebx,%eax)\n    pushl 64(%ebx,%eax)\n    pushl $-1\n    call *8(%ebx)\n"
    "    incl %esi\n    movl %esi, 48(%ebx)\n    jmp 2b\n"
    "3:  pushl $0\n    pushl 32(%ebx)\n    call *16(%ebx)\n    jmp 1b\n"
    "notice_code32_end:\n"
    ".code64\n");
_Static_assert(FIELD_OFFSET(struct notice_block, head) == 40 && FIELD_OFFSET(struct notice_block, queue) == 64
               && NOTICE_BLOCK_AT + sizeof(struct notice_block) <= 4096, "The code above has these offsets in it");

static BOOL notice_process_machine(HANDLE process, USHORT *own, USHORT *native)
{
    notice_machines ask = (notice_machines)(void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlWow64GetProcessMachines");
    *own = *native = 0;
    return ask && ask(process, own, native) >= 0;
}

#ifndef NOTICE_NEEDED
/* ARM64 Wine; ntdll is asked because DroidDeck's Proton calls the system x64 elsewhere (gcm_start.c). */
static BOOL notice_needed(void)
{
    USHORT own, native;
    return GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")
        && notice_process_machine(GetCurrentProcess(), &own, &native) && native == 0xAA64;
}
#define NOTICE_NEEDED notice_needed
#endif

/* An export of a 32-bit module in another process, or 0. */
static ULONG_PTR notice_export32(HANDLE process, const char *wanted)
{
    HMODULE modules[512];
    DWORD needed = 0;
    if (!K32EnumProcessModulesEx(process, modules, sizeof(modules), &needed, LIST_MODULES_32BIT)) return 0;
    for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < ARRAYSIZE(modules); i++) {
        char name[MAX_PATH];
        if (!K32GetModuleBaseNameA(process, modules[i], name, MAX_PATH) || lstrcmpiA(name, "ntdll.dll")) continue;
        BYTE *base = (BYTE *)modules[i];
        IMAGE_DOS_HEADER dos;
        IMAGE_NT_HEADERS32 nt;
        IMAGE_EXPORT_DIRECTORY table;
        if (!ReadProcessMemory(process, base, &dos, sizeof(dos), NULL) || dos.e_magic != IMAGE_DOS_SIGNATURE
            || !ReadProcessMemory(process, base + dos.e_lfanew, &nt, sizeof(nt), NULL) || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386
            || !ReadProcessMemory(process, base + nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress,
                                  &table, sizeof(table), NULL)) continue;
        for (DWORD at = 0; at < table.NumberOfNames; at++) {
            DWORD rva;
            WORD ordinal;
            char found[64] = "";
            if (!ReadProcessMemory(process, base + table.AddressOfNames + at * 4, &rva, 4, NULL)
                || !ReadProcessMemory(process, base + rva, found, strlen(wanted) + 1, NULL) || memcmp(found, wanted, strlen(wanted) + 1)) continue;
            if (ReadProcessMemory(process, base + table.AddressOfNameOrdinals + at * 2, &ordinal, 2, NULL)
                && ReadProcessMemory(process, base + table.AddressOfFunctions + ordinal * 4, &rva, 4, NULL)) return (ULONG_PTR)(base + rva);
        }
    }
    return 0;
}

/* A function of the game's ntdll. Wine has the 64-bit one at one address in every process. */
static ULONG_PTR notice_function(const char *name)
{
    return notice_game.narrow ? notice_export32(notice_game.process, name)
        : (ULONG_PTR)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name);
}

static HANDLE notice_event(HANDLE *here)
{
    HANDLE there = NULL;
    *here = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (*here) DuplicateHandle(GetCurrentProcess(), *here, notice_game.process, &there, 0, FALSE, DUPLICATE_SAME_ACCESS);
    return there;
}

/* Puts the thread into the game `pid`, once. The lock is held. */
static BOOL notice_prepare(DWORD pid)
{
    if (notice_game.pid == pid && WaitForSingleObject(notice_game.process, 0) == WAIT_TIMEOUT) return notice_game.page != NULL;
    if (notice_game.process) CloseHandle(notice_game.process);
    if (notice_game.go) CloseHandle(notice_game.go);
    if (notice_game.done) CloseHandle(notice_game.done);
    ZeroMemory(&notice_game, sizeof(notice_game));
    HANDLE process = OpenProcess(NOTICE_RIGHTS, FALSE, pid);
    if (!process) return FALSE;
    notice_game.pid = pid;
    notice_game.process = process;
    USHORT own, native;
    notice_game.narrow = notice_process_machine(process, &own, &native) && own == IMAGE_FILE_MACHINE_I386;
    struct notice_block block = {.wait = notice_function("NtWaitForSingleObject"), .flush = notice_function("NtFlushInstructionCache"),
        .set = notice_function("NtSetEvent"), .go = (ULONG_PTR)notice_event(&notice_game.go), .done = (ULONG_PTR)notice_event(&notice_game.done)};
#ifdef NOTICE_FLUSH
    block.flush = (ULONG_PTR)NOTICE_FLUSH;
#endif
    if (!block.wait || !block.flush || !block.set || !block.go || !block.done) return FALSE;
    BYTE *page = NULL;
    if (!notice_game.narrow) page = VirtualAllocEx(process, NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    /* A 32-bit thread reaches the first 4 GB only. Taken places are not tried: the game hears of every request. */
    else for (ULONG_PTR low = 0x10000000; !page && low < 0x7F000000; low += 0x100000) {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQueryEx(process, (void *)low, &info, sizeof(info)) || info.State != MEM_FREE) continue;
        page = VirtualAllocEx(process, (void *)low, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    }
    const BYTE *code = notice_game.narrow ? notice_code32 : notice_code64, *end = notice_game.narrow ? notice_code32_end : notice_code64_end;
    if (!page || !notice_original_write(process, page, code, end - code, NULL)
        || !notice_original_write(process, page + NOTICE_BLOCK_AT, &block, sizeof(block), NULL)) return FALSE;
    /* Without a word to the game's own libraries (2): they would do work for a thread that is none of theirs. */
    notice_thread create = (notice_thread)(void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateThreadEx");
    HANDLE thread = NULL;
    if (!create || create(&thread, THREAD_ALL_ACCESS, NULL, process, page, page + NOTICE_BLOCK_AT, 2, 0, 0, 0, NULL) < 0)
        thread = CreateRemoteThread(process, NULL, 0, (LPTHREAD_START_ROUTINE)(void *)page, page + NOTICE_BLOCK_AT, 0, NULL);
    if (!thread) return FALSE;
    CloseHandle(thread);
    notice_game.page = page;
    return TRUE;
}

/* How many notices the game has not done yet. */
static DWORD notice_waiting(void)
{
    DWORD tail = notice_game.head;
    ReadProcessMemory(notice_game.process, notice_game.page + NOTICE_BLOCK_AT + FIELD_OFFSET(struct notice_block, tail), &tail, sizeof(tail), NULL);
    return notice_game.head - tail;
}

/* Has the game drop what FEX made of these bytes. */
static void notice_send(DWORD pid, void *address, SIZE_T size)
{
    AcquireSRWLockExclusive(&notice_lock);
    if (notice_prepare(pid)) {
        BYTE *block = notice_game.page + NOTICE_BLOCK_AT;
        ULONGLONG entry[2] = {(ULONG_PTR)address, size};
        /* A game paused for so many changes: the newest notice then covers this one too. */
        BOOL full = notice_waiting() >= NOTICE_QUEUE;
        DWORD at = full ? notice_game.head - 1 : notice_game.head;
        BYTE *slot = block + FIELD_OFFSET(struct notice_block, queue) + at % NOTICE_QUEUE * sizeof(entry);
        ULONGLONG last[2];
        if (full && ReadProcessMemory(notice_game.process, slot, last, sizeof(last), NULL)) {
            ULONGLONG start = min(last[0], entry[0]), stop = max(last[0] + last[1], entry[0] + entry[1]);
            entry[0] = start;
            entry[1] = stop - start;
        }
        DWORD head = at + 1;
        if (notice_original_write(notice_game.process, slot, entry, sizeof(entry), NULL)
            && notice_original_write(notice_game.process, block + FIELD_OFFSET(struct notice_block, head), &head, sizeof(head), NULL)) {
            notice_game.head = head;
            SetEvent(notice_game.go);
            ULONGLONG deadline = GetTickCount64() + (notice_game.behind ? 0 : NOTICE_WAIT_MS), now;
            while ((notice_game.behind = notice_waiting() != 0) && (now = GetTickCount64()) < deadline)
                WaitForSingleObject(notice_game.done, (DWORD)(deadline - now));
        }
    }
    ReleaseSRWLockExclusive(&notice_lock);
}

/* The process to tell when `buffer` is new code at `address`; 0 when nobody needs to know. */
static DWORD notice_wanted(HANDLE process, void *address, const void *buffer, SIZE_T size)
{
    DWORD pid = GetProcessId(process);
    MEMORY_BASIC_INFORMATION info;
    if (!pid || pid == GetCurrentProcessId() || !size) return 0;
    if (!VirtualQueryEx(process, address, &info, sizeof(info)) || !(info.Protect & NOTICE_RUNNABLE)) return 0;
    BYTE old[NOTICE_COMPARE];
    SIZE_T read = 0;
    if (size <= sizeof(old) && ReadProcessMemory(process, address, old, size, &read) && read == size && !memcmp(old, buffer, size)) return 0;
    return pid;
}

static BOOL WINAPI noticed_write(HANDLE process, LPVOID address, LPCVOID buffer, SIZE_T size, SIZE_T *written)
{
    DWORD pid = notice_wanted(process, address, buffer, size);
    BOOL done = notice_original_write(process, address, buffer, size, written);
    DWORD error = GetLastError();
    if (done && pid) notice_send(pid, address, size);
    SetLastError(error);
    return done;
}

static LONG NTAPI noticed_nt_write(HANDLE process, PVOID address, const void *buffer, SIZE_T size, SIZE_T *written)
{
    DWORD pid = notice_wanted(process, address, buffer, size);
    LONG status = notice_original_nt_write(process, address, buffer, size, written);
    if (status >= 0 && pid) notice_send(pid, address, size);
    return status;
}

/* A jump to `target` within 4 GB above `base`, where an export table can point; NULL when that is full. */
static BYTE *notice_jump(BYTE *base, void *target)
{
    for (ULONG_PTR at = ((ULONG_PTR)base + 0xFFFF) & ~0xFFFFull; at < (ULONG_PTR)base + 0xFFF00000ull; at += 0x10000) {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery((void *)at, &info, sizeof(info))) return NULL;
        if (info.State != MEM_FREE) {
            at = ((ULONG_PTR)info.BaseAddress + info.RegionSize - 1) & ~0xFFFFull;
            continue;
        }
        BYTE *page = VirtualAlloc((void *)at, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!page) continue;
        const BYTE jump[] = {0xFF, 0x25, 0, 0, 0, 0}; /* jmp [rip+0] */
        memcpy(page, jump, sizeof(jump));
        memcpy(page + sizeof(jump), &target, sizeof(target));
        return page;
    }
    return NULL;
}

/* Where `library` keeps the address of its own function `name`; NULL without one. */
static DWORD *notice_export(BYTE *base, const char *name)
{
    if (!base) return NULL;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY place = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!place.VirtualAddress) return NULL;
    IMAGE_EXPORT_DIRECTORY *table = (IMAGE_EXPORT_DIRECTORY *)(base + place.VirtualAddress);
    DWORD *names = (DWORD *)(base + table->AddressOfNames), *functions = (DWORD *)(base + table->AddressOfFunctions);
    WORD *ordinals = (WORD *)(base + table->AddressOfNameOrdinals);
    for (DWORD i = 0; i < table->NumberOfNames; i++) {
        if (strcmp((const char *)base + names[i], name)) continue;
        DWORD *slot = &functions[ordinals[i]];
        /* One that points into the table names a function of another library. */
        return *slot >= place.VirtualAddress && *slot < place.VirtualAddress + place.Size ? NULL : slot;
    }
    return NULL;
}

/* Whoever looks the function up from now on gets what is at `value`; returns what it was, 0 when nothing changed. */
static DWORD notice_point(DWORD *slot, DWORD value)
{
    DWORD protection, before = *slot;
    if (!value || !VirtualProtect(slot, sizeof(*slot), PAGE_READWRITE, &protection)) return 0;
    *slot = value;
    VirtualProtect(slot, sizeof(*slot), protection, &protection);
    return before;
}

/* .NET and Lua included, a program gets the replacement when it asks `library` for `name`. */
static BOOL notice_replace_export(const WCHAR *library, const char *name, void *replacement)
{
    BYTE *base = (BYTE *)GetModuleHandleW(library), *jump;
    DWORD *slot = notice_export(base, name);
    return slot && (jump = notice_jump(base, replacement)) && notice_point(slot, (DWORD)(jump - base));
}

/*
 * On ARM the starter loads this library with a thread of its own before the program runs. Free Pascal, which Cheat Engine
 * and the trainers made with it are written in, takes that thread for the program's first and counts from there. When it
 * ends, the count is 0, and from then on the memory of a thread that ends is not handed over: what is freed later writes
 * into memory that belongs to somebody else by then, and Cheat Engine shows an internal error. So the loading thread gives
 * up its block of Free Pascal's thread variables, and its end is not counted. The block stays, 5 KB once.
 */
#define THREAD_VARIABLES 4096 /* at least; the C runtimes keep less than that for a thread */
static void notice_forget_thread(void)
{
    HANDLE heap = GetProcessHeap();
    for (DWORD slot = 0; slot < TLS_MINIMUM_AVAILABLE; slot++) {
        void *block = TlsGetValue(slot);
        MEMORY_BASIC_INFORMATION info;
        /* A slot can hold any number: only what is an address is looked up in the heap. */
        if (!block || (ULONG_PTR)block & 15 || !VirtualQuery(block, &info, sizeof(info)) || info.State != MEM_COMMIT
            || info.Type != MEM_PRIVATE || !HeapValidate(heap, 0, block)) continue;
        SIZE_T size = HeapSize(heap, 0, block);
        if (size != (SIZE_T)-1 && size >= THREAD_VARIABLES) TlsSetValue(slot, NULL);
    }
}

/* To be called before the program runs; its own imports of the two functions are the caller's to replace. */
static BOOL notice_install(void)
{
    if (!NOTICE_NEEDED()) return FALSE;
    notice_original_write = (notice_write)(void (*)(void))GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "WriteProcessMemory");
    notice_original_nt_write = (notice_nt_write)(void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtWriteVirtualMemory");
    if (!notice_original_write || !notice_original_nt_write) return FALSE;
    notice_replace_export(L"kernel32.dll", "WriteProcessMemory", (void *)noticed_write);
    notice_replace_export(L"kernelbase.dll", "WriteProcessMemory", (void *)noticed_write);
    notice_replace_export(L"ntdll.dll", "NtWriteVirtualMemory", (void *)noticed_nt_write);
    notice_replace_export(L"ntdll.dll", "ZwWriteVirtualMemory", (void *)noticed_nt_write);
    return TRUE;
}
#endif
