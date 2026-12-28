import struct
from collections import defaultdict

import capstone

RIP_RELATIVE_OPCODES = {0x8D: "lea", 0x8B: "mov", 0x89: "mov", 0x63: "movsxd", 0x3B: "cmp", 0x39: "cmp"}


class XrefIndex:
    def __init__(self, image):
        self.image = image
        self.by_target = defaultdict(list)
        self._verifier = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        self._verifier.detail = True
        self._build()

    def _build(self):
        for section in self.image.code_sections():
            body = self.image.data[section.raw_offset : section.raw_offset + section.raw_size]
            base = self.image.image_base + section.rva
            limit = len(body) - 7
            position = 0
            while position < limit:
                rex = body[position]
                if 0x48 <= rex <= 0x4F:
                    opcode = body[position + 1]
                    if opcode in RIP_RELATIVE_OPCODES:
                        modrm = body[position + 2]
                        if (modrm & 0xC7) == 0x05:
                            disp = struct.unpack_from("<i", body, position + 3)[0]
                            site = base + position
                            target = site + 7 + disp
                            if self._decodes_to(body, position, site, target):
                                self.by_target[target].append(site)
                position += 1

    def _decodes_to(self, body, position, site, target):
        decoded = next(self._verifier.disasm(body[position : position + 15], site), None)
        if decoded is None or decoded.size != 7:
            return False
        for operand in decoded.operands:
            if operand.type == capstone.x86.X86_OP_MEM and operand.mem.base == capstone.x86.X86_REG_RIP:
                return site + decoded.size + operand.mem.disp == target
        return False

    def references_to(self, target_va):
        return list(self.by_target.get(target_va, ()))
