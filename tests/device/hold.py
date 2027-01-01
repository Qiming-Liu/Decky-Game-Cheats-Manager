"""Copies a game's main program so that it opens but never runs the game.

Its code and data are in memory as in the real game, so an original trainer or
cheat table finds and changes them. It starts watch.exe from its own folder.

    hold.py game.exe folder/game.exe [GameAssembly.dll ...]

Libraries named are loaded, without running them, from the same folder. 64-bit only.
"""
import struct
import sys

SECTION = 0x1000
KERNEL32 = ("WinExec", "LoadLibraryExA", "Sleep")
IMPORTS, NAMES, STRINGS, CODE, DATA = 0x100, 0x140, 0x200, 0x400, 0x800


def held(program: bytes, libraries=(), watcher="watch.exe") -> bytes:
    image = bytearray(program)

    def number(at, kind="I"):
        return struct.unpack_from("<" + kind, image, at)[0]

    header = number(0x3C)
    count = number(header + 6, "H")
    optional = header + 24
    if number(optional, "H") != 0x20B:
        raise ValueError("Only 64-bit programs")
    section_unit, file_unit, size = number(optional + 32), number(optional + 36), number(optional + 56)
    table = optional + number(header + 20, "H")
    slot = table + 40 * count
    first_data = min(number(table + 40 * i + 20) or 1 << 31 for i in range(count))
    # Without room for another header, the last section makes way: relocations, or what a packer needs to run.
    replace = slot + 40 > first_data
    if replace:
        slot -= 40
        if number(slot + 8) < SECTION:
            raise ValueError("No room for a section")
        address, length = number(slot + 12), number(slot + 8)
    else:
        address, length = -(-size // section_unit) * section_unit, SECTION
    raw = -(-len(image) // file_unit) * file_unit

    page = bytearray(SECTION)

    def put(at, data):
        page[at:at + len(data)] = data
        return address + at

    at = STRINGS
    for i, name in enumerate(KERNEL32):
        reference = put(at, b"\0\0" + name.encode() + b"\0")
        at += len(name) + 5
        for start in (IMPORTS, NAMES):
            struct.pack_into("<Q", page, start + 8 * i, reference)
    struct.pack_into("<IIIII", page, 0, address + NAMES, 0, 0, put(at, b"KERNEL32.dll\0"), address + IMPORTS)

    code = bytearray(b"\x48\x83\xec\x28")  # sub rsp, 40
    at = DATA

    def load_text(text):
        nonlocal at
        target = put(at, text.encode() + b"\0")
        at += len(text) + 1
        code.extend(b"\x48\x8d\x0d" + struct.pack("<i", target - (address + CODE + len(code) + 7)))  # lea rcx, text

    def call(name):
        code.extend(b"\xff\x15" + struct.pack("<i", address + IMPORTS + 8 * KERNEL32.index(name) - (address + CODE + len(code) + 6)))

    for library in libraries:
        load_text(library)
        code.extend(b"\x31\xd2\x41\xb8\x01\0\0\0")  # xor edx, edx; mov r8d, DONT_RESOLVE_DLL_REFERENCES
        call("LoadLibraryExA")
    load_text(watcher)
    code.extend(b"\xba\x01\0\0\0")  # mov edx, SW_SHOWNORMAL
    call("WinExec")
    loop = len(code)
    code.extend(b"\xb9\xe8\x03\0\0")  # mov ecx, 1000
    call("Sleep")
    code.extend(b"\xeb" + struct.pack("<b", loop - len(code) - 2))
    page[CODE:CODE + len(code)] = code

    image.extend(bytes(raw - len(image)) + page)
    image[slot:slot + 40] = struct.pack("<8sIIIIIIHHI", b".hold", length, address, SECTION, raw, 0, 0, 0, 0, 0xE0000020)
    if not replace:
        struct.pack_into("<H", image, header + 6, count + 1)
        struct.pack_into("<I", image, optional + 56, address + SECTION)
    struct.pack_into("<I", image, optional + 16, address + CODE)
    struct.pack_into("<I", image, optional + 64, 0)
    directories = optional + 112
    struct.pack_into("<II", image, directories + 8, address, 40)
    # Signature, relocations, TLS, load configuration, bound and delayed imports, import addresses, .NET.
    for i in (4, 5, 9, 10, 11, 12, 13, 14):
        struct.pack_into("<II", image, directories + 8 * i, 0, 0)
    return bytes(image)


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as source:
        result = held(source.read(), sys.argv[3:])
    with open(sys.argv[2], "wb") as target:
        target.write(result)
