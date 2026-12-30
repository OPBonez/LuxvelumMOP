import re
import struct

LAMP_NAMES = re.compile(r"LAMP|LANTERN|TORCH|CANDLE|CANDELABRA|CHANDELIER|BRAZIER|BRAIZER|SCONCE|CAMP_?FIRE|BONFIRE|"
                        r"FIREPLACE|FIRE_?PIT|_LIGHT_\d|_WALLLIGHT|IRONLIGHT|LIGHTPOST|CHRISTMASLIGHT|STRINGLIGHTS|"
                        r"GNOME_LIGHT|FORGE_\d|OVEN_\d")
NOT_LAMPS = re.compile(r"_OFF|UNLIT|EXTINGUISHED|WRECKED|LAMPBASE|LAVALAMP|BASKET|ABYSSAL|LIGHTNING|BRAZIERFLAME")
FIRES = re.compile(r"TORCH|BRAZIER|BRAIZER|SCONCE|FIRE_?\d|CAMP_?FIRE|BONFIRE|FIREPLACE|FIRE_?PIT|FORGE|OVEN")
CANDLES = re.compile(r"CANDLE")
SMALL_LIGHTS = re.compile(r"CHRISTMASLIGHT|STRINGLIGHTS")
POSTS = re.compile(r"POST|STREET|TOWNLAMP|OUTDOOR|ROADLAMP|STONELAMP")
FLAME_TEXTURES = re.compile(r"FLAME|FIRE|LICK")
GLOW_TEXTURES = re.compile(r"GLOW|FLARE|GLOBE|HALO|STAR|LIGHT")
NOT_GLOWING = re.compile(r"SMOKE|SPARK|EMBER|DUST|MIST|STEAM|CLOUD|MOTH|SPLASH|RAYLIGHT|BEAM")
FIRE_LIGHT = (1.5, 0.71, 0.24)
POST_LIGHT = (1.5, 0.83, 0.30)
LANTERN_LIGHT = (1.0, 0.62, 0.30)
CANDLE_LIGHT = (0.70, 0.47, 0.25)
SMALL_LIGHT = (0.30, 0.22, 0.12)
WARM_GREEN = 0.9
LEAST_CHANNEL = 0.35
LEAST_ALPHA = 0.02
ADDITIVE_BLEND = 3
TEXTURES = 0x50
VERTICES = 0x3C
COLOURS = 0x48
WEIGHTS = 0x58
RENDER_FLAGS = 0x70
TEXTURE_LOOKUP = 0x80
WEIGHT_LOOKUP = 0x90
PARTICLES = 0x128
VERTEX_SIZE = 48
COLOUR_SIZE = 40
WEIGHT_SIZE = 20
BATCH_SIZE = 24
SUBMESH_SIZE = 48
PARTICLE_SIZE = 492
PARTICLE_COLOUR = 0x104
PACKED_TEXTURES = 0x10000000
WHOLE_ALPHA = 32767.0
SMALL_TEXTURE = 16


def file_name(path):
    return re.split(r"[\\/]", path)[-1].strip().upper()


def unpacked(colour):
    return (colour >> 11) / 31.0, (colour >> 5 & 63) / 63.0, (colour & 31) / 31.0


def mixed(first, second, share):
    return tuple(a + (b - a) * share for a, b in zip(first, second))


def block_alphas(data, start, smooth):
    if not smooth:
        bits = int.from_bytes(data[start : start + 8], "little")
        return [(bits >> 4 * index & 15) / 15.0 for index in range(16)]
    first, second = data[start], data[start + 1]
    steps = 7 if first > second else 5
    table = [first, second] + [first + (second - first) * step / steps for step in range(1, steps)]
    table = (table + [0, 255])[:8]
    bits = int.from_bytes(data[start + 2 : start + 8], "little")
    return [table[bits >> 3 * index & 7] / 255.0 for index in range(16)]


def block_texels(data, start, alphas):
    first, second, chosen = struct.unpack_from("<HHI", data, start)
    clear = alphas is None and first <= second
    ends = unpacked(first), unpacked(second)
    shares = (0.5, 0.0) if clear else (1 / 3, 2 / 3)
    table = [*ends, *(mixed(*ends, share) for share in shares)]
    for index in range(16):
        entry = chosen >> 2 * index & 3
        alpha = alphas[index] if alphas else 0.0 if clear and entry == 3 else 1.0
        yield table[entry], alpha


def texels(data):
    encoding, alpha_depth, alpha_encoding = data[8:11]
    width, height = struct.unpack_from("<II", data, 12)
    starts, sizes = struct.unpack_from("<16I", data, 20), struct.unpack_from("<16I", data, 84)
    level = 0
    while level < 15 and sizes[level + 1] and max(width >> level, height >> level) > SMALL_TEXTURE:
        level += 1
    start, count = starts[level], max(width >> level, 1) * max(height >> level, 1)
    if encoding == 1:
        for index in range(count):
            blue, green, red = data[148 + 4 * data[start + index] :][:3]
            alpha = data[start + count + index] / 255.0 if alpha_depth == 8 else 1.0
            yield (red / 255.0, green / 255.0, blue / 255.0), alpha
    elif encoding == 2:
        block = 8 if alpha_depth <= 1 else 16
        for offset in range(start, start + sizes[level] - block + 1, block):
            alphas = block_alphas(data, offset, alpha_encoding == 7) if block == 16 else None
            yield from block_texels(data, offset + block - 8, alphas)
    elif encoding == 3:
        for offset in range(start, start + 4 * count, 4):
            blue, green, red, alpha = data[offset : offset + 4]
            yield (red / 255.0, green / 255.0, blue / 255.0), alpha / 255.0


def texture_colour(data):
    if not data or data[:4] != b"BLP2":
        return (1.0, 1.0, 1.0)
    total, sums = 0.0, [0.0, 0.0, 0.0]
    for colour, alpha in texels(data):
        weight = max(colour) * alpha
        total += weight
        sums = [value + channel * weight for value, channel in zip(sums, colour)]
    return tuple(value / total for value in sums) if total else (1.0, 1.0, 1.0)


def mean_value(model, offset, layout):
    count, lists = struct.unpack_from("<II", model, offset + 12)
    if not count or lists + 8 > len(model):
        return None
    values, start = struct.unpack_from("<II", model, lists)
    size = struct.calcsize(layout)
    if not values or start + values * size > len(model):
        return None
    rows = list(struct.iter_unpack(layout, model[start : start + values * size]))
    return [sum(column) / values for column in zip(*rows)]


def listed(model, offset):
    return struct.unpack_from("<II", model, offset)


def texture_names(model):
    count, start = listed(model, TEXTURES)
    names = []
    for index in range(count):
        length, name = struct.unpack_from("<II", model, start + 16 * index + 8)
        names.append(model[name : name + length].split(b"\0")[0].decode("latin1"))
    return names


def surface_centre(model, corners):
    start = listed(model, VERTICES)[1]
    points = [struct.unpack_from("<3f", model, start + VERTEX_SIZE * corner) for corner in corners]
    total, sums = 0.0, [0.0, 0.0, 0.0]
    for first, second, third in zip(points[::3], points[1::3], points[2::3]):
        a = [second[axis] - first[axis] for axis in range(3)]
        b = [third[axis] - first[axis] for axis in range(3)]
        cross = (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
        area = sum(value * value for value in cross) ** 0.5
        total += area
        sums = [value + area * (p + q + r) / 3.0 for value, p, q, r in zip(sums, first, second, third)]
    return [value / total for value in sums] if total > 0.0 else None


def batch_tint(model, colour, weight):
    tint, alpha = (1.0, 1.0, 1.0), 1.0
    count, start = listed(model, COLOURS)
    if colour < count:
        tint = mean_value(model, start + COLOUR_SIZE * colour, "<3f") or tint
        alpha *= (mean_value(model, start + COLOUR_SIZE * colour + 20, "<h") or [WHOLE_ALPHA])[0] / WHOLE_ALPHA
    count, start = listed(model, WEIGHT_LOOKUP)
    if weight < count:
        track = struct.unpack_from("<H", model, start + 2 * weight)[0]
        count, start = listed(model, WEIGHTS)
        if track < count:
            alpha *= (mean_value(model, start + WEIGHT_SIZE * track, "<h") or [WHOLE_ALPHA])[0] / WHOLE_ALPHA
    return tint, alpha


def glowing_surfaces(model, skin, textures):
    if not skin or skin[:4] != b"SKIN":
        return
    lists = struct.unpack_from("<10I", skin, 4)
    vertices = struct.unpack_from("<%dH" % lists[0], skin, lists[1])
    corners = struct.unpack_from("<%dH" % lists[2], skin, lists[3])
    flags = listed(model, RENDER_FLAGS)[1]
    lookup = listed(model, TEXTURE_LOOKUP)[1]
    for index in range(lists[8]):
        batch = struct.unpack_from("<12H", skin, lists[9] + BATCH_SIZE * index)
        if struct.unpack_from("<H", model, flags + 4 * batch[5] + 2)[0] < ADDITIVE_BLEND:
            continue
        texture = struct.unpack_from("<H", model, lookup + 2 * batch[8])[0]
        tint, alpha = batch_tint(model, batch[4], batch[10])
        if texture >= len(textures) or alpha < LEAST_ALPHA:
            continue
        _, level, _, _, first, count = struct.unpack_from("<6H", skin, lists[7] + SUBMESH_SIZE * batch[2])
        first += level << 16
        centre = surface_centre(model, [vertices[corner] for corner in corners[first : first + count]])
        if centre:
            yield 2, textures[texture], centre, tint


def glowing_particles(model, textures):
    count, start = listed(model, PARTICLES)
    for offset in range(start, start + count * PARTICLE_SIZE, PARTICLE_SIZE):
        flags = struct.unpack_from("<I", model, offset + 4)[0]
        texture = struct.unpack_from("<H", model, offset + 22)[0]
        texture = texture & 31 if flags & PACKED_TEXTURES else texture
        if texture >= len(textures):
            continue
        additive = model[offset + 0x28] >= ADDITIVE_BLEND
        if not additive and not FLAME_TEXTURES.search(file_name(textures[texture])):
            continue
        values, colours = struct.unpack_from("<II", model, offset + PARTICLE_COLOUR + 8)
        rows = list(struct.iter_unpack("<3f", model[colours : colours + 12 * values]))
        tint = [sum(column) / len(rows) / 255.0 for column in zip(*rows)] if rows else (1.0, 1.0, 1.0)
        yield 0, textures[texture], struct.unpack_from("<3f", model, offset + 8), tint


def rank_of(kind, texture):
    if FLAME_TEXTURES.search(texture):
        return kind
    return kind + 1 if GLOW_TEXTURES.search(texture) else 4


def usual_light(name):
    for names, light in ((SMALL_LIGHTS, SMALL_LIGHT), (CANDLES, CANDLE_LIGHT), (FIRES, FIRE_LIGHT),
                         (POSTS, POST_LIGHT)):
        if names.search(name):
            return light
    return LANTERN_LIGHT


def light_colour(name, colour):
    light = usual_light(name)
    red, green, blue = colour
    if max(colour) <= 0.0 or red * WARM_GREEN >= green >= blue:
        return list(light)
    return [max(channel / max(colour), LEAST_CHANNEL) * light[0] for channel in colour]


def mean_colour(colours):
    return [sum(channel) / len(colours) for channel in zip(*colours)]


def seen_colour(parts, read):
    tint = mean_colour([part[3] for part in parts])
    if tint[2] > tint[0]:
        return tint
    textures = {part[1]: texture_colour(read(part[1])) for part in parts}
    return mean_colour([[a * b for a, b in zip(textures[part[1]], part[3])] for part in parts])


def lamp_light(name, model, read):
    short = file_name(name)[:-3]
    if not LAMP_NAMES.search(short) or NOT_LAMPS.search(short) or model is None or model[:4] != b"MD20":
        return []
    textures = texture_names(model)
    parts = [*glowing_particles(model, textures), *glowing_surfaces(model, read(name[:-3] + "00.SKIN"), textures)]
    parts = [(rank_of(kind, file_name(texture)), texture, point, tint) for kind, texture, point, tint in parts
             if not NOT_GLOWING.search(file_name(texture))]
    if not parts:
        return []
    best = min(part[0] for part in parts)
    parts = [part for part in parts if part[0] == best]
    centre = [sum(axis) / len(parts) for axis in zip(*(part[2] for part in parts))]
    return [(centre, light_colour(short, seen_colour(parts, read)))]
