/*
 * Adapts the compact Win64 CONTEXT used by older Free Pascal runtimes.
 *
 * Their record omits the 96 reserved bytes at the end of XMM_SAVE_AREA32:
 * sizeof(TContext) is 0x470, while the Windows CONTEXT is 0x4d0. Native x64
 * Wine leaves those unused fields alone. ARM64EC Wine writes the complete
 * record, overwriting the caller's saved registers and return address.
 *
 * The starter loads this library before Cheat Engine's entry point, only on
 * ARM64 Wine. It recognizes the undersized FPC local-unwind helper before
 * changing the main executable's three context imports. Newer layouts and
 * every other module keep their original imports. No executable is modified
 * on disk, and exception/finally handlers still run through Wine.
 *
 * It also makes the code changes of a table's scripts count in a game that
 * runs under FEX (gcm_code_notice.h).
 *
 * And it lets Cheat Engine find Windows functions. Under ARM64 Wine a system
 * library serves both kinds of program: on disk it is an ARM64 one, and a
 * table in it says what to change for an x64 program, its list of functions
 * above all. Wine does so when it loads the library into the game. Cheat
 * Engine and its symbol library read the file on disk, though: they took it
 * for a 32-bit one, or got addresses the game never calls. So the speed hack,
 * Mono features and scripts with C code failed. The changes of that table are
 * now made in their view of the file as well; the file itself stays as it is.
 */
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <string.h>
#include "gcm_code_notice.h"

#define FPC_CONTEXT_SIZE 0x470
#define FLOAT_PREFIX 0x2a0
#define WINDOWS_VECTOR_OFFSET 0x300

typedef VOID (WINAPI *unwind_ex)(PVOID, PVOID, PEXCEPTION_RECORD, PVOID, PCONTEXT, PUNWIND_HISTORY_TABLE);
typedef VOID (WINAPI *capture_context)(PCONTEXT);
typedef PEXCEPTION_ROUTINE (WINAPI *virtual_unwind)(DWORD, DWORD64, DWORD64, PRUNTIME_FUNCTION,
                                                 PCONTEXT, PVOID *, PDWORD64, PKNONVOLATILE_CONTEXT_POINTERS);
static unwind_ex original_unwind;
static capture_context original_capture;
static virtual_unwind original_virtual;

_Static_assert(sizeof(CONTEXT) == 0x4d0, "Expected the Windows x64 CONTEXT layout");
_Static_assert(FIELD_OFFSET(CONTEXT, VectorRegister) == WINDOWS_VECTOR_OFFSET, "Unexpected vector offset");

static void compact(void *target, const CONTEXT *source)
{
    memcpy(target, source, FLOAT_PREFIX);
    memcpy((BYTE *)target + FLOAT_PREFIX, (const BYTE *)source + WINDOWS_VECTOR_OFFSET,
           FPC_CONTEXT_SIZE - FLOAT_PREFIX);
}

static void expand(CONTEXT *target, const void *source)
{
    ZeroMemory(target, sizeof(*target));
    memcpy(target, source, FLOAT_PREFIX);
    memcpy((BYTE *)target + WINDOWS_VECTOR_OFFSET, (const BYTE *)source + FLOAT_PREFIX,
           FPC_CONTEXT_SIZE - FLOAT_PREFIX);
}

static VOID WINAPI safe_unwind(PVOID frame, PVOID target, PEXCEPTION_RECORD exception,
                              PVOID result, PCONTEXT ignored, PUNWIND_HISTORY_TABLE history)
{
    /* RtlUnwindEx ignores the initial contents and never returns normally. */
    (void)ignored;
    CONTEXT context;
    original_unwind(frame, target, exception, result, &context, history);
}

static VOID WINAPI safe_capture(PCONTEXT target)
{
    CONTEXT context;
    original_capture(&context);
    /* Return the caller's snapshot, rather than this adapter's temporary frame. */
    DWORD64 base, frame;
    PVOID handler;
    PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &base, NULL);
    if (function) RtlVirtualUnwind(0, base, context.Rip, function, &context, &handler, &frame, NULL);
    compact(target, &context);
}

static PEXCEPTION_ROUTINE WINAPI safe_virtual(DWORD type, DWORD64 base, DWORD64 pc,
    PRUNTIME_FUNCTION function, PCONTEXT context, PVOID *handler, PDWORD64 frame,
    PKNONVOLATILE_CONTEXT_POINTERS pointers)
{
    CONTEXT full;
    expand(&full, context);
    PEXCEPTION_ROUTINE result = original_virtual(type, base, pc, function, &full, handler, frame, pointers);
    compact(context, &full);
    /* A provider may return pointers into the supplied context. Preserve their lifetime. */
    if (pointers) {
        for (unsigned i = 0; i < sizeof(*pointers) / sizeof(void *); i++) {
            ULONG_PTR value = (ULONG_PTR)((void **)pointers)[i];
            if (value >= (ULONG_PTR)&full && value < (ULONG_PTR)&full + sizeof(full)) {
                SIZE_T offset = value - (ULONG_PTR)&full;
                ((void **)pointers)[i] = offset < FLOAT_PREFIX ? (BYTE *)context + offset
                    : offset >= WINDOWS_VECTOR_OFFSET ? (BYTE *)context + offset - 0x60 : NULL;
            }
        }
    }
    return result;
}

#define MACHINE_ARM64 0xAA64
#define DYNAMIC_ARM64X 6
#define WINE_MARK "Wine builtin DLL"
/* Offsets in the 64-bit load configuration: where the table of changes is, and in which section. */
#define CONFIG_CHANGES_OFFSET 0xE0
#define CONFIG_CHANGES_SECTION 0xE4

typedef LPVOID(WINAPI *map_view_ex)(HANDLE, DWORD, DWORD, DWORD, SIZE_T, LPVOID);
static map_view_ex original_view_ex;

/* A file as it lies on disk, mapped whole. */
struct image { BYTE *view; SIZE_T size; const IMAGE_NT_HEADERS64 *nt; const IMAGE_SECTION_HEADER *sections; };

/* `length` bytes at an address of the loaded library, in its file; NULL when they are not in there. */
static BYTE *in_file(const struct image *image, SIZE_T address, SIZE_T length)
{
    SIZE_T at = 0;
    if (address < image->nt->OptionalHeader.SizeOfHeaders) at = address;
    else for (WORD i = 0; i < image->nt->FileHeader.NumberOfSections; i++) {
        const IMAGE_SECTION_HEADER *section = &image->sections[i];
        if (address < section->VirtualAddress || address - section->VirtualAddress >= section->SizeOfRawData) continue;
        at = section->PointerToRawData + (address - section->VirtualAddress);
        break;
    }
    return at && at < image->size && length <= image->size - at ? image->view + at : NULL;
}

/* The changes for x64 programs, as Wine makes them (apply_arm64x_relocations): pages of 16-bit entries, each an
 * offset, a kind and a size, some followed by data. */
static void change_for_x64(const struct image *image, const BYTE *change, const BYTE *end)
{
    while (end - change >= (LONG_PTR)sizeof(IMAGE_BASE_RELOCATION)) {
        const IMAGE_BASE_RELOCATION *block = (const IMAGE_BASE_RELOCATION *)change;
        if (block->SizeOfBlock < sizeof(*block) || block->SizeOfBlock > (SIZE_T)(end - change)) return;
        const WORD *entry = (const WORD *)(block + 1), *last = (const WORD *)(change + block->SizeOfBlock);
        while (entry < last && *entry) {
            WORD offset = *entry & 0xfff, kind = (*entry >> 12) & 3, argument = *entry >> 14;
            entry++;
            SIZE_T length = kind == 2 ? 4 : (SIZE_T)1 << argument;
            if (kind == 1 && (SIZE_T)(last - entry) < length / sizeof(WORD)) return;
            if (kind == 2 && entry >= last) return;
            BYTE *target = in_file(image, (SIZE_T)block->VirtualAddress + offset, length);
            if (kind == 0 && target) ZeroMemory(target, length);
            if (kind == 1) {
                if (target) memcpy(target, entry, length);
                entry += length / sizeof(WORD);
            }
            if (kind == 2) {
                LONG value, by = *entry++ * (argument & 2 ? 8 : 4);
                if (target) {
                    memcpy(&value, target, sizeof(value));
                    value += argument & 1 ? -by : by;
                    memcpy(target, &value, sizeof(value));
                }
            }
        }
        change += block->SizeOfBlock;
    }
}

/* Where the changes for x64 programs are, in `end` where they stop; NULL for any other file. */
static const BYTE *find_changes(struct image *image, const BYTE **end)
{
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)image->view;
    if (image->size < 0x1000 || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x800) return NULL;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(image->view + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != MACHINE_ARM64
        || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC || nt->FileHeader.NumberOfSections > 32) return NULL;
    image->nt = nt;
    image->sections = IMAGE_FIRST_SECTION(nt);
    DWORD offset, size, config = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG].VirtualAddress;
    WORD section;
    const BYTE *fields = config ? in_file(image, config, CONFIG_CHANGES_SECTION + sizeof(section)) : NULL;
    if (!fields) return NULL;
    memcpy(&offset, fields + CONFIG_CHANGES_OFFSET, sizeof(offset));
    memcpy(&section, fields + CONFIG_CHANGES_SECTION, sizeof(section));
    if (!offset || !section || section > nt->FileHeader.NumberOfSections) return NULL;
    SIZE_T address = (SIZE_T)image->sections[section - 1].VirtualAddress + offset;
    const BYTE *table = in_file(image, address, 8);
    if (!table) return NULL;
    DWORD version;
    memcpy(&version, table, sizeof(version));
    memcpy(&size, table + 4, sizeof(size));
    if (version != 1 || !in_file(image, address, 8 + (SIZE_T)size)) return NULL;
    const BYTE *stop = table + 8 + size;
    for (table += 8; stop - table >= 12;) {
        ULONGLONG symbol;
        memcpy(&symbol, table, sizeof(symbol));
        memcpy(&size, table + 8, sizeof(size));
        table += 12;
        if (size > (SIZE_T)(stop - table)) return NULL;
        if (symbol == DYNAMIC_ARM64X) {
            *end = table + size;
            return table;
        }
        table += size;
    }
    return NULL;
}

/* Whether an address belongs to one of the three libraries every program has at the same place. */
static const char *const SAME_PLACE[] = {"ntdll.dll", "kernelbase.dll", "kernel32.dll"};
static BOOL in_same_place(const BYTE *address)
{
    for (unsigned i = 0; i < ARRAYSIZE(SAME_PLACE); i++) {
        const BYTE *base = (const BYTE *)GetModuleHandleA(SAME_PLACE[i]);
        const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
        if (address >= base && address < base + nt->OptionalHeader.SizeOfImage) return TRUE;
    }
    return FALSE;
}

/* EnterCriticalSection and a good hundred others are only names in kernel32 and kernelbase: "see ntdll's function".
 * Wine's symbol library takes the place of that text for the function, and a script that calls it crashes the game.
 * In the view these entries lead to the real functions. */
static void follow_forwards(const struct image *image)
{
    IMAGE_DATA_DIRECTORY place = image->nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    const IMAGE_EXPORT_DIRECTORY *table = (const IMAGE_EXPORT_DIRECTORY *)in_file(image, place.VirtualAddress, sizeof(*table));
    const char *own = table ? (const char *)in_file(image, table->Name, 16) : NULL;
    BYTE *base = NULL;
    for (unsigned i = 0; own && i < ARRAYSIZE(SAME_PLACE); i++) if (!lstrcmpiA(own, SAME_PLACE[i])) base = (BYTE *)GetModuleHandleA(own);
    DWORD *functions = base ? (DWORD *)in_file(image, table->AddressOfFunctions, table->NumberOfFunctions * sizeof(DWORD)) : NULL;
    for (DWORD i = 0; functions && i < table->NumberOfFunctions; i++) {
        if (functions[i] < place.VirtualAddress || functions[i] >= place.VirtualAddress + place.Size) continue;
        const char *text = (const char *)in_file(image, functions[i], 64), *dot = text ? strchr(text, '.') : NULL;
        char library[16];
        if (!dot || dot - text + sizeof(".dll") > sizeof(library)) continue;
        memcpy(library, text, dot - text);
        memcpy(library + (dot - text), ".dll", sizeof(".dll"));
        HMODULE target = GetModuleHandleA(library);
        const BYTE *function = target ? (const BYTE *)(void (*)(void))GetProcAddress(target, dot + 1) : NULL;
        /* The table holds distances from the library's start, upwards only. */
        if (function && in_same_place(function) && function > base && (ULONG_PTR)(function - base) <= MAXDWORD)
            functions[i] = (DWORD)(function - base);
    }
}

/* A view of a whole file; of a library that serves both kinds of program, as an x64 program has it in memory. */
static LPVOID WINAPI x64_view_ex(HANDLE mapping, DWORD access, DWORD high, DWORD low, SIZE_T size, LPVOID wanted)
{
    BYTE *view = original_view_ex(mapping, access, high, low, size, wanted);
    DWORD error = GetLastError(), ignored;
    MEMORY_BASIC_INFORMATION info;
    const BYTE *end;
    /* Cheat Engine maps files to read them with FILE_MAP_COPY. */
    if (view && !high && !low && (access == FILE_MAP_COPY || access == FILE_MAP_READ) && VirtualQuery(view, &info, sizeof(info))) {
        struct image image = {.view = view, .size = info.RegionSize};
        const BYTE *changes = find_changes(&image, &end);
        if (changes && access == FILE_MAP_READ) {
            /* Pages of its own can only be changed in a view made for that. Without one the old view stays. */
            BYTE *own = original_view_ex(mapping, FILE_MAP_COPY, 0, 0, size, NULL);
            if (own) {
                UnmapViewOfFile(view);
                image.view = view = own;
            }
            changes = own ? find_changes(&image, &end) : NULL;
        }
        if (changes) {
            change_for_x64(&image, changes, end);
            follow_forwards(&image);
            /* For a file with this mark Wine's symbol library turns to a copy built for x64 alone, with other addresses. */
            if (!memcmp(view + sizeof(IMAGE_DOS_HEADER), WINE_MARK, sizeof(WINE_MARK) - 1)) ZeroMemory(view + sizeof(IMAGE_DOS_HEADER), sizeof(WINE_MARK) - 1);
            if (access == FILE_MAP_READ) VirtualProtect(view, image.size, PAGE_READONLY, &ignored);
        }
    }
    SetLastError(error);
    return view;
}

static LPVOID WINAPI x64_view(HANDLE mapping, DWORD access, DWORD high, DWORD low, SIZE_T size)
{
    return x64_view_ex(mapping, access, high, low, size, NULL);
}

static HMODULE(WINAPI *original_load_a)(LPCSTR);
static HMODULE(WINAPI *original_load_w)(LPCWSTR);

/* The symbol library maps files itself. It binds that function while it is loaded, so for that moment the system's
 * libraries hand out the one above; nothing else in Cheat Engine gets it. */
static HMODULE load_symbol_library(LPCSTR narrow, LPCWSTR wide)
{
    static const struct { const WCHAR *library; const char *name; void *replacement; } views[] = {
        {L"kernelbase.dll", "MapViewOfFile", (void *)x64_view}, {L"kernelbase.dll", "MapViewOfFileEx", (void *)x64_view_ex},
        {L"kernel32.dll", "MapViewOfFile", (void *)x64_view}, {L"kernel32.dll", "MapViewOfFileEx", (void *)x64_view_ex}
    };
    static SRWLOCK lock = SRWLOCK_INIT;
    static DWORD jumps[ARRAYSIZE(views)];
    DWORD *slots[ARRAYSIZE(views)], before[ARRAYSIZE(views)] = {0};
    AcquireSRWLockExclusive(&lock);
    for (unsigned i = 0; i < ARRAYSIZE(views); i++) {
        BYTE *base = (BYTE *)GetModuleHandleW(views[i].library);
        slots[i] = notice_export(base, views[i].name);
        if (slots[i] && !jumps[i]) {
            BYTE *jump = notice_jump(base, views[i].replacement);
            jumps[i] = jump ? (DWORD)(jump - base) : 0;
        }
        if (slots[i]) before[i] = notice_point(slots[i], jumps[i]);
    }
    HMODULE module = narrow ? original_load_a(narrow) : original_load_w(wide);
    DWORD error = GetLastError();
    for (unsigned i = 0; i < ARRAYSIZE(views); i++) if (before[i]) notice_point(slots[i], before[i]);
    ReleaseSRWLockExclusive(&lock);
    SetLastError(error);
    return module;
}

static HMODULE WINAPI load_a(LPCSTR path)
{
    const char *name = path;
    for (const char *at = path; at && *at; at++) if (*at == '\\' || *at == '/') name = at + 1;
    return name && !lstrcmpiA(name, "dbghelp.dll") ? load_symbol_library(path, NULL) : original_load_a(path);
}

static HMODULE WINAPI load_w(LPCWSTR path)
{
    const WCHAR *name = path;
    for (const WCHAR *at = path; at && *at; at++) if (*at == L'\\' || *at == L'/') name = at + 1;
    return name && !lstrcmpiW(name, L"dbghelp.dll") ? load_symbol_library(NULL, path) : original_load_w(path);
}

/* What Cheat Engine's own import `name` becomes on ARM; NULL to leave it. */
static void *arm_replacement(const char *name, void *original)
{
    if (!strcmp(name, "WriteProcessMemory")) return (void *)noticed_write;
    if (!strcmp(name, "MapViewOfFile")) return original_view_ex ? (void *)x64_view : NULL;
    if (!strcmp(name, "LoadLibraryA")) {
        original_load_a = (HMODULE(WINAPI *)(LPCSTR))original;
        return original_view_ex ? (void *)load_a : NULL;
    }
    if (!strcmp(name, "LoadLibraryW")) {
        original_load_w = (HMODULE(WINAPI *)(LPCWSTR))original;
        return original_view_ex ? (void *)load_w : NULL;
    }
    return NULL;
}

/* The compiler's local-unwind helper has one compact context and no other locals.
 * Check its complete argument setup, stack restore and import thunk, not an address
 * tied to one Cheat Engine release. A corrected compiler allocates a larger frame. */
static BOOL compact_runtime(BYTE *base, const IMAGE_NT_HEADERS *nt, ULONG_PTR unwind)
{
    static const BYTE prefix[] = {
        0x48,0x8d,0xa4,0x24,0x58,0xfb,0xff,0xff,0x48,0x89,0xc8,
        0x48,0xc7,0x44,0x24,0x28,0,0,0,0,0x48,0x8d,0x4c,0x24,0x30,
        0x48,0x89,0x4c,0x24,0x20,0x48,0x89,0xc1,0x4d,0x31,0xc9,
        0x4d,0x31,0xc0,0xe8
    };
    static const BYTE suffix[] = {0x90,0x48,0x8d,0xa4,0x24,0xa8,0x04,0,0,0xc3};
    IMAGE_DATA_DIRECTORY directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    SIZE_T size = nt->OptionalHeader.SizeOfImage;
    if (!directory.VirtualAddress || directory.VirtualAddress >= size || directory.Size > size - directory.VirtualAddress)
        return FALSE;
    const RUNTIME_FUNCTION *entries = (const RUNTIME_FUNCTION *)(base + directory.VirtualAddress);
    for (unsigned i = 0; i < directory.Size / sizeof(*entries); i++) {
        DWORD rva = entries[i].BeginAddress;
        if (rva >= size || size - rva < 54) continue;
        const BYTE *code = base + rva;
        if (memcmp(code, prefix, sizeof(prefix)) || memcmp(code + 44, suffix, sizeof(suffix))) continue;
        LONG displacement;
        memcpy(&displacement, code + 40, sizeof(displacement));
        LONGLONG thunk = (LONGLONG)rva + 44 + displacement;
        if (thunk < 0 || (ULONGLONG)thunk + 6 > size || base[thunk] != 0xff || base[thunk + 1] != 0x25) continue;
        memcpy(&displacement, base + thunk + 2, sizeof(displacement));
        LONGLONG slot = thunk + 6 + displacement;
        if (slot < 0 || (ULONGLONG)slot + sizeof(ULONG_PTR) > size) continue;
        ULONG_PTR value;
        memcpy(&value, base + slot, sizeof(value));
        if (value == unwind) return TRUE;
    }
    return FALSE;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return TRUE;
    BOOL arm = notice_install();
    if (arm) notice_forget_thread();
    if (arm) original_view_ex = (map_view_ex)(void (*)(void))GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "MapViewOfFileEx");
    IMAGE_DATA_DIRECTORY imports = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!imports.VirtualAddress) return TRUE;
    struct patch { const char *name; void *replacement; void **original; ULONG_PTR *slot; } patches[] = {
        {"RtlUnwindEx", safe_unwind, (void **)&original_unwind, NULL},
        {"RtlCaptureContext", safe_capture, (void **)&original_capture, NULL},
        {"RtlVirtualUnwind", safe_virtual, (void **)&original_virtual, NULL}
    };
    for (IMAGE_IMPORT_DESCRIPTOR *entry = (IMAGE_IMPORT_DESCRIPTOR *)(base + imports.VirtualAddress); entry->Name; entry++) {
        if (!entry->OriginalFirstThunk) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + entry->OriginalFirstThunk);
        IMAGE_THUNK_DATA *slots = (IMAGE_THUNK_DATA *)(base + entry->FirstThunk);
        for (; names->u1.AddressOfData; names++, slots++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *name = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            void *replacement = arm ? arm_replacement((const char *)name->Name, (void *)(ULONG_PTR)slots->u1.Function) : NULL;
            DWORD protection;
            if (replacement && VirtualProtect(&slots->u1.Function, sizeof(ULONG_PTR), PAGE_READWRITE, &protection)) {
                slots->u1.Function = (ULONG_PTR)replacement;
                VirtualProtect(&slots->u1.Function, sizeof(ULONG_PTR), protection, &protection);
            }
            for (unsigned i = 0; i < ARRAYSIZE(patches); i++) {
                if (!strcmp((const char *)name->Name, patches[i].name)) {
                    patches[i].slot = (ULONG_PTR *)&slots->u1.Function;
                    *patches[i].original = (void *)(ULONG_PTR)slots->u1.Function;
                }
            }
        }
    }
    for (unsigned i = 0; i < ARRAYSIZE(patches); i++) if (!patches[i].slot) return TRUE;
    if (!compact_runtime(base, nt, (ULONG_PTR)original_unwind)) return TRUE;
    /* Make every slot writable before changing any: an attach failure leaves no dangling hooks. */
    DWORD protections[ARRAYSIZE(patches)];
    unsigned writable = 0;
    for (; writable < ARRAYSIZE(patches); writable++) {
        if (!VirtualProtect(patches[writable].slot, sizeof(ULONG_PTR), PAGE_READWRITE, &protections[writable])) break;
    }
    BOOL ready = writable == ARRAYSIZE(patches);
    if (ready) for (unsigned i = 0; i < ARRAYSIZE(patches); i++) *patches[i].slot = (ULONG_PTR)patches[i].replacement;
    while (writable) {
        writable--;
        DWORD ignored;
        VirtualProtect(patches[writable].slot, sizeof(ULONG_PTR), protections[writable], &ignored);
    }
    return ready;
}
