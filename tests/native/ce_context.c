/* Run by do-not-break.test.mjs: MinGW-w64, then Wine.
 * The fake APIs write the whole Windows record, reproducing ARM64EC's
 * overflow without requiring an ARM device or Cheat Engine. */
#define NOTICE_NEEDED() TRUE
#include "../../native/gcm_ce_context.c"
#include <assert.h>
#include <stdio.h>

struct guarded_context { BYTE before[16], context[FPC_CONTEXT_SIZE], after[16]; };

static void guards(const struct guarded_context *value)
{
    for (unsigned i = 0; i < 16; i++) {
        assert(value->before[i] == 0xa5);
        assert(value->after[i] == 0xa5);
    }
}

static VOID WINAPI full_capture(PCONTEXT context)
{
    memset(context, 0, sizeof(*context));
    context->Rax = 42;
    context->VectorRegister[0].Low = 123;
    context->LastExceptionFromRip = 456;
}

static VOID WINAPI full_unwind(PVOID frame, PVOID target, PEXCEPTION_RECORD exception,
    PVOID result, PCONTEXT context, PUNWIND_HISTORY_TABLE history)
{
    (void)frame; (void)target; (void)exception; (void)result; (void)history;
    memset(context, 0, sizeof(*context));
}

static PEXCEPTION_ROUTINE WINAPI full_virtual(DWORD type, DWORD64 base, DWORD64 pc,
    PRUNTIME_FUNCTION function, PCONTEXT context, PVOID *handler, PDWORD64 frame,
    PKNONVOLATILE_CONTEXT_POINTERS pointers)
{
    (void)type; (void)base; (void)pc; (void)function; (void)handler; (void)frame;
    assert(context->Rax == 42 && context->VectorRegister[0].Low == 123);
    memset(context, 0, sizeof(*context));
    context->Rbp = 789;
    context->LastExceptionFromRip = 987;
    pointers->IntegerContext[0] = &context->Rbp;
    return NULL;
}

static void runtime_detection(void)
{
    BYTE image[2048] = {0};
    IMAGE_NT_HEADERS nt = {0};
    nt.OptionalHeader.SizeOfImage = sizeof(image);
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress = 256;
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size = sizeof(RUNTIME_FUNCTION);
    RUNTIME_FUNCTION *entry = (RUNTIME_FUNCTION *)(image + 256);
    entry->BeginAddress = 512;
    /* FPC's emitted local-unwind helper: a 0x470-byte context, shadow space,
     * one direct call to an import thunk, then the matching stack restore. */
    const BYTE helper[] = {
        0x48,0x8d,0xa4,0x24,0x58,0xfb,0xff,0xff,0x48,0x89,0xc8,
        0x48,0xc7,0x44,0x24,0x28,0,0,0,0,0x48,0x8d,0x4c,0x24,0x30,
        0x48,0x89,0x4c,0x24,0x20,0x48,0x89,0xc1,0x4d,0x31,0xc9,
        0x4d,0x31,0xc0,0xe8,0,0,0,0,0x90,0x48,0x8d,0xa4,0x24,0xa8,0x04,0,0,0xc3
    };
    memcpy(image + 512, helper, sizeof(helper));
    LONG displacement = 768 - (512 + 44);
    memcpy(image + 512 + 40, &displacement, 4);
    image[768] = 0xff; image[769] = 0x25;
    displacement = 1024 - (768 + 6);
    memcpy(image + 770, &displacement, 4);
    ULONG_PTR original = (ULONG_PTR)full_unwind;
    memcpy(image + 1024, &original, sizeof(original));
    assert(compact_runtime(image, &nt, original));
    /* The same helper with a larger context must never get compact adapters. */
    image[516] = 0xf8;
    assert(!compact_runtime(image, &nt, original));
    image[516] = helper[4];
    assert(!compact_runtime(image, &nt, original + 1));
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size = sizeof(image);
    assert(!compact_runtime(image, &nt, original));
}

/* A library file that serves ARM64 and x64 programs, as ARM64 Wine's are: marked ARM64, with a table of what to change
 * for an x64 program. GetTickCount is at 0x1010 for the one and 0x1110 for the other. */
#define FILE_SIZE 0x2000
#define HEADERS 0x80
#define TEXT 0x1000
#define DATA 0x2000
#define AT(rva) (file + 0x800 + (rva) - DATA)

static void functions(BYTE *file, DWORD directory, DWORD tick)
{
    IMAGE_EXPORT_DIRECTORY *table = (IMAGE_EXPORT_DIRECTORY *)AT(directory);
    DWORD *list = (DWORD *)AT(directory + 0x40), *names = (DWORD *)AT(directory + 0x50);
    WORD *ordinals = (WORD *)AT(directory + 0x60);
    *table = (IMAGE_EXPORT_DIRECTORY){.Name = directory + 0x70, .Base = 1, .NumberOfFunctions = 2, .NumberOfNames = 2,
        .AddressOfFunctions = directory + 0x40, .AddressOfNames = directory + 0x50, .AddressOfNameOrdinals = directory + 0x60};
    strcpy((char *)AT(directory + 0x70), "kernel32.dll");
    strcpy((char *)AT(directory + 0x80), "EnterCriticalSection");
    strcpy((char *)AT(directory + 0xa0), "GetTickCount");
    strcpy((char *)AT(directory + 0xc0), "NTDLL.RtlEnterCriticalSection");
    list[0] = directory + 0xc0;
    list[1] = tick;
    names[0] = directory + 0x80;
    names[1] = directory + 0xa0;
    ordinals[0] = 0;
    ordinals[1] = 1;
}

static void library_file(BYTE *file, BOOL with_table)
{
    memset(file, 0, FILE_SIZE);
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)file;
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = HEADERS;
    memcpy(file + sizeof(*dos), WINE_MARK, sizeof(WINE_MARK));
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(file + HEADERS);
    nt->Signature = IMAGE_NT_SIGNATURE;
    nt->FileHeader = (IMAGE_FILE_HEADER){.Machine = MACHINE_ARM64, .NumberOfSections = 2, .SizeOfOptionalHeader = sizeof(nt->OptionalHeader),
        .Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_DLL | IMAGE_FILE_LARGE_ADDRESS_AWARE};
    IMAGE_OPTIONAL_HEADER64 *optional = &nt->OptionalHeader;
    *optional = (IMAGE_OPTIONAL_HEADER64){.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC, .ImageBase = 0x180000000ull, .SectionAlignment = 0x1000,
        .FileAlignment = 0x200, .MajorSubsystemVersion = 6, .SizeOfImage = 0x4000, .SizeOfHeaders = 0x400, .Subsystem = 3, .NumberOfRvaAndSizes = 16};
    IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(nt);
    section[0] = (IMAGE_SECTION_HEADER){.Name = ".text", .Misc.VirtualSize = 0x400, .VirtualAddress = TEXT, .SizeOfRawData = 0x400, .PointerToRawData = 0x400, .Characteristics = 0x60000020};
    section[1] = (IMAGE_SECTION_HEADER){.Name = ".rdata", .Misc.VirtualSize = 0x1800, .VirtualAddress = DATA, .SizeOfRawData = 0x1800, .PointerToRawData = 0x800, .Characteristics = 0x40000040};
    functions(file, 0x2100, 0x1010);
    functions(file, 0x2300, 0x1110);
    optional->DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = (IMAGE_DATA_DIRECTORY){0x2100, 0x100};
    optional->DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG] = (IMAGE_DATA_DIRECTORY){0x2600, 0x140};
    *(DWORD *)AT(0x2800) = 1000;
    *(DWORD *)AT(0x2804) = 1000;
    *(ULONGLONG *)AT(0x2808) = ~0ull;
    if (!with_table) return;
    *(DWORD *)(AT(0x2600) + CONFIG_CHANGES_OFFSET) = 0x900;
    *(WORD *)(AT(0x2600) + CONFIG_CHANGES_SECTION) = 2;
    BYTE *start = AT(0x2900), *at = start + 8;
    #define PUT(type, value) do { type put = (value); memcpy(at, &put, sizeof(put)); at += sizeof(put); } while (0)
    PUT(ULONGLONG, 3); PUT(DWORD, 4); PUT(DWORD, 0xdeadbeef); /* a table of another kind comes first */
    PUT(ULONGLONG, DYNAMIC_ARM64X);
    BYTE *length = at;
    PUT(DWORD, 0);
    const WORD machine = HEADERS + FIELD_OFFSET(IMAGE_NT_HEADERS64, FileHeader.Machine);
    const WORD exports = HEADERS + FIELD_OFFSET(IMAGE_NT_HEADERS64, OptionalHeader.DataDirectory);
    PUT(DWORD, 0); PUT(DWORD, 20);
    PUT(WORD, machine | 1 << 12 | 1 << 14); PUT(WORD, IMAGE_FILE_MACHINE_AMD64);
    PUT(WORD, exports | 1 << 12 | 2 << 14); PUT(DWORD, 0x2300);
    PUT(WORD, 0);
    PUT(DWORD, 0x2000); PUT(DWORD, 20);
    PUT(WORD, 0x800 | 2 << 12 | 0 << 14); PUT(WORD, 3);     /* + 3 * 4 */
    PUT(WORD, 0x804 | 2 << 12 | 3 << 14); PUT(WORD, 2);     /* - 2 * 8 */
    PUT(WORD, 0x808 | 0 << 12 | 3 << 14); PUT(WORD, 0);     /* 8 bytes of zero */
    *(DWORD *)length = (DWORD)(at - length - 4);
    *(DWORD *)start = 1;
    *(DWORD *)(start + 4) = (DWORD)(at - start - 8);
}

static HANDLE open_file(const char *path, const BYTE *content)
{
    DWORD written;
    HANDLE file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, 0, NULL);
    assert(WriteFile(file, content, FILE_SIZE, &written, NULL) && written == FILE_SIZE);
    CloseHandle(file);
    return CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
}

/* What Cheat Engine and its symbol library see of the system's libraries (1.0.7). */
static void x64_views(void)
{
    static BYTE content[FILE_SIZE], plain[FILE_SIZE], again[FILE_SIZE];
    DWORD read;
    library_file(content, TRUE);
    HANDLE file = open_file("both.dll", content);
    static const struct { DWORD protection, access; } ways[] = {{PAGE_READONLY, FILE_MAP_READ}, {PAGE_WRITECOPY, FILE_MAP_COPY}};
    for (unsigned i = 0; i < ARRAYSIZE(ways); i++) {
        HANDLE mapping = CreateFileMappingA(file, NULL, ways[i].protection, 0, 0, NULL);
        BYTE *view = x64_view(mapping, ways[i].access, 0, 0, 0);
        const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(view + HEADERS);
        assert(nt->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64);
        assert(nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress == 0x2300);
        assert(*(DWORD *)(view + 0x1000) == 1012 && *(DWORD *)(view + 0x1004) == 984 && !*(ULONGLONG *)(view + 0x1008));
        assert(memcmp(view + sizeof(IMAGE_DOS_HEADER), WINE_MARK, 4));
        /* The entry that only names ntdll's function leads there. */
        BYTE *base = (BYTE *)GetModuleHandleA("kernel32.dll");
        assert(base + *(DWORD *)(view + 0x800 + 0x340) == (BYTE *)GetProcAddress(GetModuleHandleA("ntdll.dll"), "RtlEnterCriticalSection"));
        assert(UnmapViewOfFile(view));
        /* Any other look at the file, and the file itself, are as before. */
        view = original_view_ex(mapping, ways[i].access, 0, 0, 0, NULL);
        assert(!memcmp(view, content, FILE_SIZE));
        UnmapViewOfFile(view);
        view = x64_view(mapping, ways[i].access, 0, 0, 0x1000);
        assert(view);
        UnmapViewOfFile(view);
        CloseHandle(mapping);
    }
    assert(ReadFile(file, again, FILE_SIZE, &read, NULL) && !memcmp(again, content, FILE_SIZE));

    /* Files that serve one kind of program, and a damaged table, are shown as they are. */
    for (unsigned kind = 0; kind < 3; kind++) {
        library_file(plain, kind != 1);
        if (kind == 0) ((IMAGE_NT_HEADERS64 *)(plain + HEADERS))->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        if (kind == 2) *(DWORD *)(plain + 0x800 + 0x904) = 0x7fffffff;
        HANDLE other = open_file("other.dll", plain), mapping = CreateFileMappingA(other, NULL, PAGE_READONLY, 0, 0, NULL);
        BYTE *view = x64_view(mapping, FILE_MAP_READ, 0, 0, 0);
        assert(!memcmp(view, plain, FILE_SIZE));
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        CloseHandle(other);
    }

    /* Wine's symbol library, loaded as Cheat Engine does it, names the functions the game calls. */
    void *before = (void *)GetProcAddress(GetModuleHandleA("kernelbase.dll"), "MapViewOfFile");
    HMODULE symbols = load_a("C:\\windows\\system32\\dbghelp.dll");
    assert(symbols && before == (void *)GetProcAddress(GetModuleHandleA("kernelbase.dll"), "MapViewOfFile"));
    BOOL(WINAPI *start)(HANDLE, PCSTR, BOOL) = (void *)GetProcAddress(symbols, "SymInitialize");
    DWORD64(WINAPI *load)(HANDLE, HANDLE, PCSTR, PCSTR, DWORD64, DWORD, void *, DWORD) = (void *)GetProcAddress(symbols, "SymLoadModuleEx");
    BOOL(WINAPI *find)(HANDLE, PCSTR, void *) = (void *)GetProcAddress(symbols, "SymFromName");
    struct { ULONG size, type; ULONG64 reserved[2]; ULONG index, length; ULONG64 base; ULONG flags; ULONG64 value, address; ULONG reg, scope, tag, name_length, name_room; char name[64]; }
        found = {.size = 88, .name_room = 60};
    assert(start((HANDLE)4242, NULL, FALSE) && load((HANDLE)4242, NULL, "both.dll", NULL, 0x7000000000ull, 0x4000, NULL, 0) == 0x7000000000ull);
    assert(find((HANDLE)4242, "GetTickCount", &found));
    assert(found.address == 0x7000001110ull);
    CloseHandle(file);
}

int main(void)
{
    runtime_detection();
    struct guarded_context value;
    memset(&value, 0xa5, sizeof(value));
    original_capture = full_capture;
    safe_capture((PCONTEXT)value.context);
    guards(&value);
    CONTEXT full;
    expand(&full, value.context);
    assert(full.Rax == 42 && full.VectorRegister[0].Low == 123 && full.LastExceptionFromRip == 456);
    for (unsigned i = FLOAT_PREFIX; i < WINDOWS_VECTOR_OFFSET; i++) assert(((BYTE *)&full)[i] == 0);
    KNONVOLATILE_CONTEXT_POINTERS pointers = {0};
    original_virtual = full_virtual;
    safe_virtual(0, 0, 0, NULL, (PCONTEXT)value.context, NULL, NULL, &pointers);
    guards(&value);
    expand(&full, value.context);
    assert(full.Rbp == 789 && full.LastExceptionFromRip == 987);
    assert(pointers.IntegerContext[0] == (PDWORD64)(value.context + FIELD_OFFSET(CONTEXT, Rbp)));
    original_unwind = full_unwind;
    safe_unwind(NULL, NULL, NULL, NULL, (PCONTEXT)value.context, NULL);
    guards(&value);
    expand(&full, value.context);
    assert(full.Rbp == 789);
    /* Changed code (gcm_code_notice.h): Cheat Engine keeps what it looks up, and imports the function too. */
    assert(DllMain(GetModuleHandleW(NULL), DLL_PROCESS_ATTACH, NULL));
    void *volatile imported = (void *)WriteProcessMemory, *volatile notice = (void *)noticed_write;
    void *volatile map = (void *)MapViewOfFile, *volatile view = (void *)x64_view;
    void *volatile load = (void *)LoadLibraryA, *volatile loader = (void *)load_a;
    assert(imported == notice && map == view && load == loader);
    x64_views();
    puts("Compact contexts, noticed code and x64 views of the system's libraries passed");
    return 0;
}
