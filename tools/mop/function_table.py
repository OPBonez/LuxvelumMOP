import bisect
import struct


class FunctionTable:
    def __init__(self, image):
        self.image = image
        self.entries = []
        section = next((s for s in image.sections if s.name == ".pdata"), None)
        if section is None:
            return
        body = image.data[section.raw_offset : section.raw_offset + section.raw_size]
        for offset in range(0, len(body) - 11, 12):
            start, end, unwind = struct.unpack_from("<III", body, offset)
            if start == 0 and end == 0:
                continue
            self.entries.append((image.image_base + start, image.image_base + end, image.image_base + unwind))
        self.entries.sort()
        self.starts = [e[0] for e in self.entries]

    def __len__(self):
        return len(self.entries)

    def enclosing(self, va):
        index = bisect.bisect_right(self.starts, va) - 1
        if index < 0:
            return None
        start, end, _ = self.entries[index]
        if start <= va < end:
            return (start, end)
        return None

    def start_of(self, va):
        found = self.enclosing(va)
        return found[0] if found else None

    def size_of(self, va):
        found = self.enclosing(va)
        return found[1] - found[0] if found else None
