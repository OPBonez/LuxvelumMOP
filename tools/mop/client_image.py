import re
import struct
from dataclasses import dataclass

import capstone
import pefile


@dataclass(frozen=True)
class Section:
    name: str
    rva: int
    virtual_size: int
    raw_offset: int
    raw_size: int
    executable: bool


class ClientImage:
    def __init__(self, path):
        self.path = str(path)
        self.data = open(self.path, "rb").read()
        self.pe = pefile.PE(self.path, fast_load=True)
        self.image_base = self.pe.OPTIONAL_HEADER.ImageBase
        self.is_64bit = self.pe.FILE_HEADER.Machine == 0x8664
        self.timestamp = self.pe.FILE_HEADER.TimeDateStamp
        self.sections = [
            Section(
                name=s.Name.rstrip(b"\x00").decode("ascii", "replace"),
                rva=s.VirtualAddress,
                virtual_size=s.Misc_VirtualSize,
                raw_offset=s.PointerToRawData,
                raw_size=s.SizeOfRawData,
                executable=bool(s.Characteristics & 0x20000000),
            )
            for s in self.pe.sections
        ]
        self._disassembler = capstone.Cs(
            capstone.CS_ARCH_X86,
            capstone.CS_MODE_64 if self.is_64bit else capstone.CS_MODE_32,
        )
        self._disassembler.detail = True
        self._string_cache = None

    def section_of_rva(self, rva):
        for s in self.sections:
            if s.rva <= rva < s.rva + max(s.virtual_size, s.raw_size):
                return s
        return None

    def rva_to_offset(self, rva):
        s = self.section_of_rva(rva)
        if s is None or rva - s.rva >= s.raw_size:
            return None
        return s.raw_offset + (rva - s.rva)

    def va_to_offset(self, va):
        return self.rva_to_offset(va - self.image_base)

    def offset_to_va(self, offset):
        for s in self.sections:
            if s.raw_offset <= offset < s.raw_offset + s.raw_size:
                return self.image_base + s.rva + (offset - s.raw_offset)
        return None

    def read(self, va, size):
        offset = self.va_to_offset(va)
        if offset is None:
            return None
        return self.data[offset : offset + size]

    def code_sections(self):
        return [s for s in self.sections if s.executable]

    def strings(self, minimum_length=4):
        if self._string_cache is None:
            found = []
            pattern = re.compile(rb"[\x20-\x7e]{%d,}" % minimum_length)
            for match in pattern.finditer(self.data):
                va = self.offset_to_va(match.start())
                if va is not None:
                    found.append((va, match.group().decode("ascii")))
            self._string_cache = found
        return self._string_cache

    def find_strings(self, needle, exact=False):
        if exact:
            return [(va, text) for va, text in self.strings() if text == needle]
        lowered = needle.lower()
        return [(va, text) for va, text in self.strings() if lowered in text.lower()]

    def rip_relative_references(self, target_va):
        hits = []
        for section in self.code_sections():
            body = self.data[section.raw_offset : section.raw_offset + section.raw_size]
            base = self.image_base + section.rva
            for instruction in self._disassembler.disasm(body, base):
                for operand in instruction.operands:
                    if operand.type != capstone.x86.X86_OP_MEM:
                        continue
                    if operand.mem.base != capstone.x86.X86_REG_RIP:
                        continue
                    if instruction.address + instruction.size + operand.mem.disp == target_va:
                        hits.append(instruction.address)
        return hits

    def absolute_references(self, target_va):
        if self.is_64bit:
            packed = struct.pack("<Q", target_va)
        else:
            packed = struct.pack("<I", target_va)
        hits = []
        start = 0
        while True:
            at = self.data.find(packed, start)
            if at < 0:
                break
            va = self.offset_to_va(at)
            if va is not None:
                hits.append(va)
            start = at + 1
        return hits

    def disassemble(self, va, count=40):
        body = self.read(va, count * 15)
        if body is None:
            return []
        return list(self._disassembler.disasm(body, va))[:count]

    def function_start(self, va, search_back=0x2000):
        probe = va
        limit = va - search_back
        while probe > limit:
            window = self.read(probe - 0x40, 0x40)
            if window is None:
                return None
            for back in range(0x40, 0, -1):
                candidate = probe - back
                head = self.read(candidate, 6)
                if head is None:
                    continue
                if self._looks_like_prologue(head) and self._reaches(candidate, va):
                    return candidate
            probe -= 0x40
        return None

    def _looks_like_prologue(self, head):
        if head[:3] in (b"\x48\x89\x5c", b"\x48\x89\x4c", b"\x48\x89\x54", b"\x4c\x89\x44", b"\x4c\x89\x4c"):
            return True
        if head[0] == 0x55:
            return True
        if head[:2] in (b"\x40\x53", b"\x40\x55", b"\x40\x56", b"\x40\x57"):
            return True
        if head[:3] == b"\x48\x83\xec":
            return True
        if head[:4] == b"\x48\x81\xec":
            return True
        return False

    def _reaches(self, start, target):
        cursor = start
        while cursor <= target:
            block = self.read(cursor, 16)
            if block is None:
                return False
            decoded = next(self._disassembler.disasm(block, cursor), None)
            if decoded is None:
                return False
            if decoded.address == target:
                return True
            cursor += decoded.size
        return False
