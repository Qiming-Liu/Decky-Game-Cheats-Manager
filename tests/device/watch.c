/* Shows which bytes of a game's code a trainer or cheat table changes. Started by the
 * held game (hold.py), in whose folder it reads watch.cfg and writes watch.txt.
 *
 *   x86_64-w64-mingw32-gcc -O2 -mwindows -o watch.exe watch.c -luser32
 *
 * watch.cfg, one item a line: the game's process name; the module to watch; seconds to
 * wait for the trainer to find everything; then the hotkeys to press, as hexadecimal
 * key codes ("61" is Num 1, "11+61" Ctrl+Num 1). Each is pressed twice: on and off.
 * With CMD instead of keys, it compares whenever the number in watch.cmd changes: for
 * cheat tables, whose entries are switched from the panel.
 *
 * A line of watch.txt: "61 on  +49E6E3:F30F10B7>E92819D0 ... spots 1, from the original 4". */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE 4096
#define GAP 8         /* changed bytes closer than this are one spot */
#define SHOWN 40      /* spots, and bytes of each */
#define BYTES 16
#define FILL_MB 600   /* some trainers wait until the game uses as much memory as a loaded one */

static FILE *out;
static HANDLE game;
static BYTE *base, *runnable;
static SIZE_T size;

static DWORD find(const char *name)
{
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 entry = {.dwSize = sizeof(entry)};
    DWORD pid = 0;
    for (BOOL more = Process32First(list, &entry); more; more = Process32Next(list, &entry))
        if (!lstrcmpiA(entry.szExeFile, name)) pid = entry.th32ProcessID;
    CloseHandle(list);
    return pid;
}

static BOOL find_module(DWORD pid, const char *name)
{
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    MODULEENTRY32 entry = {.dwSize = sizeof(entry)};
    for (BOOL more = Module32First(list, &entry); more; more = Module32Next(list, &entry))
        if (!lstrcmpiA(entry.szModule, name)) {
            base = entry.modBaseAddr;
            size = entry.modBaseSize;
        }
    CloseHandle(list);
    return base != NULL;
}

static void fill_memory(void)
{
    SIZE_T block = 1 << 20, whole = (SIZE_T)FILL_MB << 20;
    BYTE *memory = VirtualAllocEx(game, NULL, whole, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE), *data = malloc(block);
    memset(data, 7, block);
    for (SIZE_T at = 0; memory && at < whole; at += block) WriteProcessMemory(game, memory + at, data, block, NULL);
    free(data);
}

static SIZE_T find_code(void)
{
    SIZE_T found = 0;
    MEMORY_BASIC_INFORMATION info;
    runnable = calloc(size / PAGE + 1, 1);
    for (BYTE *at = base; at < base + size && VirtualQueryEx(game, at, &info, sizeof(info)); at = (BYTE *)info.BaseAddress + info.RegionSize) {
        if (info.State != MEM_COMMIT || !(info.Protect & 0xF0)) continue;
        SIZE_T end = (BYTE *)info.BaseAddress + info.RegionSize - base;
        for (SIZE_T page = at - base; page < end && page < size; page += PAGE) {
            runnable[page / PAGE] = 1;
            found += PAGE;
        }
    }
    return found;
}

static void copy_code(BYTE *copy)
{
    for (SIZE_T at = 0; at < size; at += PAGE)
        if (runnable[at / PAGE]) ReadProcessMemory(game, base + at, copy + at, PAGE, NULL);
}

static void print_bytes(const BYTE *bytes, SIZE_T count)
{
    for (SIZE_T i = 0; i < count && i < BYTES; i++) fprintf(out, "%02X", bytes[i]);
}

/* The number of places that differ; with `show`, each with its bytes before and after. */
static int compare(const BYTE *before, const BYTE *after, BOOL show)
{
    int spots = 0;
    for (SIZE_T at = 0; at < size; at++) {
        if (!runnable[at / PAGE]) { at |= PAGE - 1; continue; }
        if (before[at] == after[at]) continue;
        SIZE_T last = at;
        for (SIZE_T next = at; next < size && next - last < GAP; next++)
            if (runnable[next / PAGE] && before[next] != after[next]) last = next;
        if (++spots <= SHOWN && show) {
            fprintf(out, " +%llX:", (unsigned long long)at);
            print_bytes(before + at, last - at + 1);
            fprintf(out, ">");
            print_bytes(after + at, last - at + 1);
        }
        at = last;
    }
    return spots;
}

static void press(const char *keys)
{
    char text[64];
    BYTE codes[4];
    int count = 0;
    lstrcpynA(text, keys, sizeof(text));
    for (char *part = strtok(text, "+"); part && count < 4; part = strtok(NULL, "+")) codes[count++] = (BYTE)strtol(part, NULL, 16);
    for (int i = 0; i < count; i++, Sleep(40)) keybd_event(codes[i], MapVirtualKeyA(codes[i], 0), 0, 0);
    Sleep(180);
    for (int i = count - 1; i >= 0; i--, Sleep(40)) keybd_event(codes[i], MapVirtualKeyA(codes[i], 0), KEYEVENTF_KEYUP, 0);
}

int main(void)
{
    char lines[64][64] = {{0}};
    int count = 0;
    FILE *file = fopen("watch.cfg", "r");
    while (file && count < 64 && fgets(lines[count], 64, file)) {
        lines[count][strcspn(lines[count], "\r\n")] = 0;
        if (lines[count][0]) count++;
    }
    if (file) fclose(file);
    out = fopen("watch.txt", "w");
    setvbuf(out, NULL, _IONBF, 0);
    DWORD pid = 0;
    for (int i = 0; i < 40 && !(pid = find(lines[0])); i++) Sleep(500);
    fprintf(out, "process %s\n", pid ? "found" : "MISSING");
    if (!pid) return 1;
    game = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    fill_memory();
    for (int i = 0; i < 40 && !find_module(pid, lines[1]); i++) Sleep(500);
    if (!base) { fprintf(out, "module MISSING\n"); return 1; }
    fprintf(out, "code %llu MB\n", (unsigned long long)find_code() >> 20);
    BYTE *original = calloc(size, 1), *before = calloc(size, 1), *now = calloc(size, 1);
    copy_code(original);
    Sleep(1000 * atoi(lines[2]));
    copy_code(before);
    fprintf(out, "at start");
    fprintf(out, " spots %d\n", compare(original, before, TRUE));
    if (count > 3 && !strcmp(lines[3], "CMD")) {
        for (int seen = 0;; Sleep(100)) {
            int asked = 0;
            FILE *command = fopen("watch.cmd", "r");
            if (!command) continue;
            if (fscanf(command, "%d", &asked) != 1) asked = 0;
            fclose(command);
            if (!asked || asked == seen) continue;
            seen = asked;
            copy_code(now);
            fprintf(out, "#%d", asked);
            int spots = compare(before, now, TRUE);
            fprintf(out, " spots %d, from the original %d\n", spots, compare(original, now, FALSE));
            memcpy(before, now, size);
        }
    }
    for (int i = 3; i < count; i++)
        for (int on = 1; on >= 0; on--) {
            press(lines[i]);
            Sleep(on ? 1500 : 900);
            copy_code(now);
            fprintf(out, "%s %s", lines[i], on ? "on " : "off");
            int spots = compare(before, now, TRUE);
            fprintf(out, " spots %d, from the original %d\n", spots, compare(original, now, FALSE));
            memcpy(before, now, size);
        }
    fprintf(out, "game %s\ndone\n", find(lines[0]) ? "alive" : "GONE");
    return 0;
}
