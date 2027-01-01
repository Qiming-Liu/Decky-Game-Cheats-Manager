/* The starter on DroidDeck's Proton, where IsWow64Process2 calls an ARM64 system x64
 * and only ntdll tells the truth. Run by do-not-break.test.mjs. With START it is the
 * whole starter, as it runs on such a system. */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static LONG NTAPI truth(HANDLE process, USHORT *own, USHORT *native) { (void)process; *own = 0x8664; *native = 0xaa64; return 0; }
static BOOL WINAPI lie(HANDLE process, USHORT *own, USHORT *native) { (void)process; *own = 0; *native = 0x8664; return TRUE; }
static FARPROC stand_in(HMODULE module, LPCSTR name)
{
    if (!strcmp(name, "RtlWow64GetProcessMachines")) return (FARPROC)(void (*)(void))truth;
    if (!strcmp(name, "IsWow64Process2")) return (FARPROC)(void (*)(void))lie;
    return GetProcAddress(module, name);
}
#define main starter_main
#define GetProcAddress stand_in
#include "../../native/gcm_start.c"
#undef main

#ifdef START
int main(void) { return starter_main(); }
#else
int main(void)
{
    BOOL right = arm64_wine();
    printf("%s ARM system: ntdll is asked first\n", right ? "ok" : "not ok");
    return !right;
}
#endif
