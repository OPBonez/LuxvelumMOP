import bz2
import hashlib
import struct
import zlib

TABLE_KEY_SEED = 0x7FED7FED
MIX_SEED = 0xEEEEEEEE
MASK = 0xFFFFFFFF
KEY_BLOCK = 0x400
HEADER_STEP = 0x200
FURTHEST_HEADER = 0x100000
FLAG_COMPRESSED = 0x200
FLAG_ENCRYPTED = 0x10000
FLAG_PATCH = 0x100000
FLAG_SINGLE_UNIT = 0x01000000
NO_FILE = 0xFFFFFFFF
METHOD_ZLIB = 2
METHOD_BZIP2 = 0x10
PATCH_BODY = 68


def crypt_table():
    table = [0] * 1280
    seed = 0x100001
    for low in range(256):
        for block in range(5):
            seed = (seed * 125 + 3) % 0x2AAAAB
            high = (seed & 0xFFFF) << 16
            seed = (seed * 125 + 3) % 0x2AAAAB
            table[low + block * 256] = high | (seed & 0xFFFF)
    return table


CRYPT = crypt_table()


def name_hash(name, kind):
    first, second = TABLE_KEY_SEED, MIX_SEED
    for character in name.upper().replace("/", "\\").encode("latin1"):
        first = CRYPT[(kind << 8) + character] ^ ((first + second) & MASK)
        second = (character + first + second + (second << 5) + 3) & MASK
    return first


def decrypt(data, key):
    count = len(data) // 4
    words = list(struct.unpack("<%dI" % count, data[: count * 4]))
    mix = MIX_SEED
    for index in range(count):
        mix = (mix + CRYPT[KEY_BLOCK + (key & 0xFF)]) & MASK
        word = words[index] ^ ((key + mix) & MASK)
        words[index] = word
        key = (((~key << 21) + 0x11111111) | (key >> 11)) & MASK
        mix = (word + mix + (mix << 5) + 3) & MASK
    return struct.pack("<%dI" % count, *words) + data[count * 4 :]


def inflate(data, size):
    if len(data) >= size:
        return data
    if data[0] == METHOD_ZLIB:
        return zlib.decompress(data[1:])
    if data[0] == METHOD_BZIP2:
        return bz2.decompress(data[1:])
    raise ValueError("compression method 0x%X" % data[0])


class MpqArchive:
    def __init__(self, path):
        self.path = path
        self.file = open(path, "rb")
        self.base = 0
        while self.file.read(4) != b"MPQ\x1a":
            self.base += HEADER_STEP
            if self.base > FURTHEST_HEADER:
                raise ValueError("no archive header in %s" % path)
            self.file.seek(self.base)
        self.file.seek(self.base)
        header = self.file.read(208)
        fields = struct.unpack_from("<IIHHIIII", header, 4)
        version, sector_shift, hash_low, block_low, self.hash_count, block_count = fields[2:]
        self.sector = 512 << sector_shift
        high_blocks, hash_high, block_high = struct.unpack_from("<QHH", header, 32) if version >= 1 else (0, 0, 0)
        hash_size, block_size = self.hash_count * 16, block_count * 16
        if version >= 3:
            hash_size, block_size = struct.unpack_from("<QQ", header, 0x44)
        self.hashes = self.table(hash_low | hash_high << 32, hash_size, self.hash_count, "(hash table)")
        self.blocks = self.table(block_low | block_high << 32, block_size, block_count, "(block table)")
        self.high = None
        if high_blocks:
            self.file.seek(self.base + high_blocks)
            self.high = struct.unpack("<%dH" % block_count, self.file.read(block_count * 2))

    def __getstate__(self):
        return {name: value for name, value in self.__dict__.items() if name != "file"}

    def __setstate__(self, state):
        self.__dict__.update(state)
        self.file = open(self.path, "rb")

    def table(self, offset, stored, count, name):
        self.file.seek(self.base + offset)
        data = decrypt(self.file.read(min(stored, count * 16)), name_hash(name, 3))
        return inflate(data, count * 16)

    def find(self, name):
        first, second = name_hash(name, 1), name_hash(name, 2)
        slot = name_hash(name, 0) & (self.hash_count - 1)
        for _ in range(self.hash_count):
            one, two, _, _, block = struct.unpack_from("<IIHHI", self.hashes, slot * 16)
            if block == NO_FILE:
                return None
            if one == first and two == second and block < NO_FILE - 1:
                return block
            slot = (slot + 1) & (self.hash_count - 1)
        return None

    def read(self, name):
        block = self.find(name)
        if block is None:
            return None, False
        offset, stored, size, flags = struct.unpack_from("<4I", self.blocks, block * 16)
        if flags & FLAG_ENCRYPTED:
            raise ValueError("%s is encrypted in %s" % (name, self.path))
        self.file.seek(self.base + offset + (self.high[block] << 32 if self.high else 0))
        data = self.file.read(stored)
        is_patch = bool(flags & FLAG_PATCH)
        if is_patch:
            information = struct.unpack_from("<I", data)[0]
            size = struct.unpack_from("<I", data, 8)[0]
            data = data[information:]
        if flags & FLAG_SINGLE_UNIT:
            return inflate(data, size), is_patch
        if not flags & FLAG_COMPRESSED:
            return data[:size], is_patch
        sectors = (size + self.sector - 1) // self.sector
        starts = struct.unpack_from("<%dI" % (sectors + 1), data)
        pieces = []
        for index in range(sectors):
            expected = min(self.sector, size - index * self.sector)
            pieces.append(inflate(data[starts[index] : starts[index + 1]], expected))
        return b"".join(pieces), is_patch


def unpack_runs(data):
    size = struct.unpack_from("<I", data)[0]
    out = bytearray(size)
    source, target = 4, 0
    while source < len(data) and target < size:
        control = data[source]
        source += 1
        if control & 0x80:
            count = (control & 0x7F) + 1
            out[target : target + count] = data[source : source + count]
            source += count
            target += count
        else:
            target += control + 1
    return bytes(out[:size])


def signed(value):
    return -(value & 0x7FFFFFFF) if value & 0x80000000 else value


def apply_patch(old, patch):
    magic, patch_size, _, size_after = struct.unpack_from("<4s3I", patch)
    if magic != b"PTCH":
        raise ValueError("not a patch")
    before, after = patch[24:40], patch[40:56]
    _, transform_size, kind = struct.unpack_from("<4sI4s", patch, 56)
    body = patch[PATCH_BODY:]
    if kind == b"COPY":
        return body[:size_after]
    if hashlib.md5(old).digest() != before:
        raise ValueError("the patch is for another file")
    packed = transform_size - 12 < patch_size
    data = unpack_runs(body) if packed else body
    _, control_size, data_size, _ = struct.unpack_from("<8s3Q", data)
    differences = 32 + control_size
    extra = differences + data_size
    position = 0
    out = bytearray()
    for control in range(32, 32 + control_size, 12):
        add, copy, move = struct.unpack_from("<3I", data, control)
        source = old[position : position + add].ljust(add, b"\0")
        out += bytes((one + two) & 0xFF for one, two in zip(data[differences : differences + add], source))
        differences += add
        position += add
        out += data[extra : extra + copy]
        extra += copy
        position += signed(move)
    if hashlib.md5(out).digest() != after:
        raise ValueError("the patched file is not the expected one")
    return bytes(out)


class PatchedFiles:
    def __init__(self, originals, patches):
        self.originals = originals
        self.patches = patches

    def read(self, name):
        content = None
        for archive in self.originals:
            content, _ = archive.read(name)
            if content is not None:
                break
        for archive in self.patches:
            update, is_patch = archive.read(name)
            if update is None:
                continue
            content = apply_patch(content or b"", update) if is_patch else update
        return content
