/* gcm_code_notice.h with a stand-in game: a second copy of this program, whose
 * health falls all the time. Run by do-not-break.test.mjs. Built without ASLR, so both copies have the
 * same addresses. */
#include <windows.h>
static LONG NTAPI heard(HANDLE process, void *address, SIZE_T size);
#define NOTICE_NEEDED() TRUE
#define NOTICE_FLUSH heard
#include "../../native/gcm_code_notice.h"
#include <stdio.h>

#define CHECK(what, condition) do { if (condition) printf("ok %s\n", what); else { printf("not ok %s (line %d)\n", what, __LINE__); failed = 1; } } while (0)

/* In the game: what it was told, and its values. */
static struct { LONG count; void *address; SIZE_T size; HANDLE process; } told;
static struct { int health, gold; float stamina; short ammo; long long score; } hero = {100000, 50, 100.0f, 30, 5000000000LL};
static int *volatile remote = &hero.gold;
static LONG running, busy;

static LONG NTAPI heard(HANDLE process, void *address, SIZE_T size)
{
    told.process = process;
    told.address = address;
    told.size = size;
    InterlockedIncrement(&told.count);
    return 0;
}

__attribute__((noinline, aligned(64))) static void hurt(int *health) { __asm__ volatile("subl $1, (%0)\n\tnop\n\tnop" :: "r"(health) : "memory"); }

static int play(void)
{
    ULONG_PTR cookie;
    LONG(NTAPI *lock)(ULONG, ULONG *, ULONG_PTR *) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrLockLoaderLock");
    LONG(NTAPI *unlock)(ULONG, ULONG_PTR) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrUnlockLoaderLock");
    for (running = 1;; Sleep(5)) {
        hurt(&hero.health);
        /* A second of loading, during which no new thread gets going. */
        if (busy != 1) continue;
        lock(0, NULL, &cookie);
        busy = 2;
        Sleep(1000);
        unlock(0, cookie);
        busy = 0;
    }
}

static HANDLE game;
static BOOL get(const void *address, void *value, SIZE_T size) { return ReadProcessMemory(game, address, value, size, NULL); }
static LONG notices(void) { LONG count = -1; get(&told.count, &count, sizeof(count)); return count; }
static int health(void) { int value = 0; get(&hero.health, &value, sizeof(value)); return value; }
static BOOL falling(void) { int before = health(); Sleep(200); return health() < before; }

int main(int argc, char **argv)
{
    (void)argv;
    if (argc > 1) return play();
    setvbuf(stdout, NULL, _IONBF, 0);
    int failed = 0;
    WCHAR path[MAX_PATH], command[MAX_PATH + 16];
    GetModuleFileNameW(NULL, path, MAX_PATH);
    wsprintfW(command, L"\"%s\" play", path);
    STARTUPINFOW startup = {.cb = sizeof(startup)};
    PROCESS_INFORMATION child;
    if (!CreateProcessW(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &child)) return 1;
    /* As trainers open it: without the right to start a thread. */
    game = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION, FALSE, child.dwProcessId);
    for (LONG up = 0; !up; Sleep(20)) get(&running, &up, sizeof(up));

    BYTE *code = (BYTE *)hurt, original[3], nothing[3] = {0x90, 0x90, 0x90};
    memcpy(original, code, 3);
    notice_install();
    /* The ways trainers reach the function: looked up in either library, or one level lower. */
    notice_write kernel = (notice_write)(void (*)(void))GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "WriteProcessMemory");
    notice_write base = (notice_write)(void (*)(void))GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "WriteProcessMemory");
    notice_nt_write low = (notice_nt_write)(void (*)(void))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtWriteVirtualMemory");
    SIZE_T written = 0;

    CHECK("the game runs", falling() && !notices());
    BOOL done = kernel(game, code, nothing, 3, &written) && written == 3;
    void *address = NULL;
    SIZE_T size = 0;
    HANDLE process = NULL;
    get(&told.address, &address, sizeof(address));
    get(&told.size, &size, sizeof(size));
    get(&told.process, &process, sizeof(process));
    CHECK("changed code: the game is told what changed",
          done && notices() == 1 && address == code && size == 3 && process == GetCurrentProcess());
    CHECK("changed code: it takes effect", !falling());
    CHECK("changed code: the same bytes again are not news", kernel(game, code, nothing, 3, NULL) && notices() == 1);
    done = base(game, code, original, 3, NULL);
    LONG count = notices();
    CHECK("changed code: kernelbase's function too, and the original comes back", done && count == 2 && falling());
    LONG status = low(game, code, nothing, 3, &written);
    count = notices();
    status |= low(game, code, original, 3, &written);
    CHECK("changed code: NtWriteVirtualMemory too", !status && count == 3 && notices() == 4);

    int gold = 99999, far_gold = 7, value;
    float stamina = 55.5f, stamina_now = 0;
    short ammo = 500, ammo_now = 0;
    long long score = 7000000000LL, score_now = 0;
    kernel(game, &hero.gold, &gold, sizeof(gold), NULL);
    kernel(game, &hero.stamina, &stamina, sizeof(stamina), NULL);
    kernel(game, &hero.ammo, &ammo, sizeof(ammo), NULL);
    kernel(game, &hero.score, &score, sizeof(score), NULL);
    get(&hero.gold, &value, sizeof(value));
    get(&hero.stamina, &stamina_now, sizeof(stamina_now));
    get(&hero.ammo, &ammo_now, sizeof(ammo_now));
    get(&hero.score, &score_now, sizeof(score_now));
    BOOL kept = value == gold && stamina_now == stamina && ammo_now == ammo && score_now == score;
    int *pointer = NULL;
    get((const void *)&remote, &pointer, sizeof(pointer));
    kernel(game, pointer, &far_gold, sizeof(far_gold), NULL);
    get(&hero.gold, &value, sizeof(value));
    CHECK("values: written as they are, also behind a pointer, and the game is left alone", kept && value == far_gold && notices() == 4);

    BYTE own = code[3];
    DWORD before;
    VirtualProtect(code, 16, PAGE_EXECUTE_READWRITE, &before);
    own ^= 1;
    CHECK("a program's own code is its own business", kernel(GetCurrentProcess(), code + 3, &own, 1, NULL) && notices() == 4);
    SetLastError(0);
    CHECK("a write that fails still fails", !kernel(game, (void *)16, &gold, 4, NULL) && GetLastError() && notices() == 4);

    SuspendThread(child.hThread);
    ULONGLONG start = GetTickCount64();
    for (int i = 0; i < 40; i++) kernel(game, code, i & 1 ? original : nothing, 3, NULL);
    ResumeThread(child.hThread);
    CHECK("a game whose main thread is paused is told as well", notices() == 44 && GetTickCount64() - start < 10000 && falling());

    LONG state = 1;
    for (kernel(game, &busy, &state, sizeof(state), NULL); state != 2; Sleep(5)) get(&busy, &state, sizeof(state));
    start = GetTickCount64();
    kernel(game, code, nothing, 3, NULL);
    BOOL soon = GetTickCount64() - start < 400 && notices() == 45;
    Sleep(1500);
    CHECK("a game that is loading is told at once", soon && notices() == 45 && !falling());

    /* Cheat Engine can pause a whole game. More changes than the queue holds, then the game goes on. */
    LONG(NTAPI *pause)(HANDLE) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSuspendProcess");
    LONG(NTAPI *resume)(HANDLE) = (void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtResumeProcess");
    pause(child.hProcess);
    start = GetTickCount64();
    for (int i = 0; i < 101; i++) {
        BYTE unused = (BYTE)(i / 2);
        if (i & 1) kernel(game, code + 8, &unused, 1, NULL);
        else kernel(game, code, i & 2 ? nothing : original, 3, NULL);
    }
    ULONGLONG took = GetTickCount64() - start;
    BOOL held = notices() == 45;
    resume(child.hProcess);
    Sleep(300);
    get(&told.address, &address, sizeof(address));
    get(&told.size, &size, sizeof(size));
    CHECK("a paused game is told when it goes on, and nobody waits meanwhile", held && took < 2000 && notices() == 45 + NOTICE_QUEUE
          && address == code && size == 9 && falling());

    /* The thread in the game stays: thousands of changes neither add threads nor take long. */
    start = GetTickCount64();
    for (int i = 0; i < 4000; i++) kernel(game, code, i & 1 ? original : nothing, 3, NULL);
    CHECK("thousands of changes go through one thread", notices() == 45 + NOTICE_QUEUE + 4000 && GetTickCount64() - start < 20000 && falling());

    TerminateProcess(child.hProcess, 0);
    WaitForSingleObject(child.hProcess, 5000);
    CHECK("a game that ended does no harm", !kernel(game, code, nothing, 3, NULL));
    return failed;
}
