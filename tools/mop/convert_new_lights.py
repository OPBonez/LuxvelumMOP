import argparse
import math
import struct
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import convert_client_lights as old
from build_lamps import client_files, locale_files, text_at
from mpq_archive import MpqArchive

DESCRIPTION = ("Add fog lights for the maps and zones of Cataclysm and Mists of Pandaria to a fogdata.bin, placed and "
               "coloured by the 5.4.8 client's own light tables, with the layers of the Classic light whose lighting "
               "in the 5.4.8 client is most alike. The lights already in the file stay as they are, except the Classic "
               "ones inside the zones that Cataclysm added to the old continents, and inside some that it reshaped: "
               "Azshara, the Barrens, the Western Plaguelands, Silverpine Forest, Dustwallow Marsh and Thousand "
               "Needles. With --nights the new fog dims at night as that archive's light table does.")
LIGHT_DATA_FILE = "DBFilesClient\\LightData.dbc"
SELECTED_LAYER_FLAG = 0x8
CLEAR_WATER_SLOT = 1
STORM_WATER_SLOT = 3
WATER_SLOTS = (CLEAR_WATER_SLOT, STORM_WATER_SLOT)
WATER_DENSITY_RANGE = (0.5, 1.0)
USUAL_WATER_HIDES = (0.2, 0.41)
USUAL_WATER_BRIGHTNESS = (0.8, 3.0)
USUAL_WATER_YARDS = 25.0
USUAL_WATER_DEPTH = 5.0
DENSITY_SCALE = 0.01
LAYER_START = 4
LAYER_UPPER_FALLOFF = 7
LAYER_LOWER_FALLOFF = 9
LAYER_INTENSITY = 11
NOON = 1440
NIGHT = 2760
NO_GRADING_CURVE = 0
FOG_COLOURS = (old.LAYER_EMISSIVE, old.LAYER_SHADOW_EMISSIVE, old.LAYER_NOISE_FADE)
PACKED_COLOURS = (old.LAYER_DIFFUSE, *FOG_COLOURS)
HEADER = "<4I"
HEADER_START = 4
ROWS_START = 20
LIGHT_ROW = "<2i5f8i"
LIGHT_DATA_ROW = "<3I18I3f"
LIGHT_PARAMS_ROW = "<10I"
SKYBOX_ROW = "<3I"
ZONE_LIGHT_ROW = "<4I"
ZONE_POINT_ROW = "<2I2fI"
MAP_ROW = "<19i"
MAP_EXPANSION = 15
LIGHT_PARAMS_SKYBOX = 2
DATA_COLOURS = 3
DATA_FOG_END = 21
DATA_BANDS = {old.DIRECT_BAND: 0, old.AMBIENT_BAND: 1, old.SKY_TOP_BAND: 2, old.SKY_MIDDLE_BAND: 3, old.FOG_BAND: 7,
              old.SUN_BAND: 8}
RESHAPED_ID_BASE = 2500000
CATACLYSM_ID_BASE = 3000000
PANDARIA_ID_BASE = 4000000
MISTS_OF_PANDARIA = 4
PANDARIA_MAPS = frozenset({860})
EASTERN_KINGDOMS = 0
KALIMDOR = 1
NEW_ZONES_ON_OLD_MAPS = (147, 155, 156, 157, 237, 323)
RESHAPED_ZONES = (141, 145, 146, 153, 154, 158, 295, 300)
AZSHARA_LIGHT = 247
AZSHARA_YARDS_SEEN_BEFORE = 667.0
THOUSAND_NEEDLES_LIGHT = 230
INSIDE_THOUSAND_NEEDLES = tuple(range(2812, 2821))
CONTINUED_LIGHTS = {AZSHARA_LIGHT: AZSHARA_LIGHT, 28: 28, 31: 31, 34: 31, 211: THOUSAND_NEEDLES_LIGHT,
                    THOUSAND_NEEDLES_LIGHT: THOUSAND_NEEDLES_LIGHT, 198: 198, 231: 231, 253: 253,
                    **dict.fromkeys(INSIDE_THOUSAND_NEEDLES, THOUSAND_NEEDLES_LIGHT)}
STORMS_OF_ANOTHER = {253: 198}
SAME_IN_STORMS = (2546, 2618, 2619, 2682, 2683)
SINGING_POOLS_PARAMS = 1071
SUN_AND_FOG_SHARES = {SINGING_POOLS_PARAMS: (0.04, 0.65)}
LEAST_OUTLINE_POINTS = 3
BORROWED_ID_STEP = 10000
BORROWED_POSITION = (1.0, 0.0, 1.0)
VASHJIR = (EASTERN_KINGDOMS, (-8400.0, -3700.0), (2800.0, 8800.0))


def rows(data, layout):
    count, _, size, _ = struct.unpack_from(HEADER, data, HEADER_START)
    if size != struct.calcsize(layout):
        raise SystemExit("a table has records of %d bytes, not %d" % (size, struct.calcsize(layout)))
    return [struct.unpack_from(layout, data, ROWS_START + index * size) for index in range(count)]


def texts(data):
    count, _, size, _ = struct.unpack_from(HEADER, data, HEADER_START)
    return data[ROWS_START + count * size:]


class ClientTables:
    def __init__(self, folder):
        self.shared = client_files(folder)
        self.localised = locale_files(folder)

    def read(self, name):
        path = "DBFilesClient\\%s.dbc" % name
        data = self.shared.read(path) or self.localised.read(path)
        if not data:
            raise SystemExit("the client has no %s" % name)
        return data


def moments_by_params(table):
    found = {}
    for row in rows(table, LIGHT_DATA_ROW):
        found.setdefault(row[1], []).append(row)
    for moments in found.values():
        moments.sort(key=lambda row: row[2])
    return found


def colour_of(band):
    return lambda row: old.rgb_bytes(row[DATA_COLOURS + DATA_BANDS[band]])


class ClientLighting(old.ClientLighting):
    def __init__(self, tables, band_probes, nights=None):
        self.lights = placed(rows(tables.read("Light"), LIGHT_ROW))
        self.band_probes = band_probes
        self.light_params = {row[0]: row for row in rows(tables.read("LightParams"), LIGHT_PARAMS_ROW)}
        self.skyboxes = named_skyboxes(tables.read("LightSkybox"))
        self.moments = moments_by_params(tables.read("LightData"))
        self.night_moments = moments_by_params(nights) if nights else self.moments
        self.bands = {}

    def band(self, params_id, key, value_of, dimmed=False):
        name = params_id, key, dimmed
        if name not in self.bands:
            moments = (self.night_moments if dimmed else self.moments).get(params_id, ())
            self.bands[name] = old.Band([row[2] for row in moments], [value_of(row) for row in moments])
        return self.bands[name]

    def dimmed_times(self, params_id):
        times = {row[2] for moments in (self.moments, self.night_moments) for row in moments.get(params_id, ())}
        dims = any(self.dimming(params_id, old.FOG_BAND, time) != 1.0 for time in times)
        return sorted(times) if dims else []

    def dimming(self, params_id, band, half_minute):
        plain, dimmed = (self.band(params_id, band, colour_of(band), at_night).at(half_minute)
                         for at_night in (False, True))
        if not plain or not dimmed or max(plain) < 1.0:
            return 1.0
        return old.luminance(old.linear(dimmed)) / old.luminance(old.linear(plain))

    def int_band(self, params_id, band):
        found = self.band(params_id, band, colour_of(band))
        return found if found.times else None

    def fog_distance(self, params_id, half_minute):
        value = self.band(params_id, "distance", lambda row: row[DATA_FOG_END]).at(half_minute)
        return value / old.CLIENT_UNITS_PER_YARD if value and value > 0.0 else None

    def has_lighting(self, params_id):
        return params_id in self.moments


def at_origin(light):
    return light[2:5] == (0.0, 0.0, 0.0)


def placed(lights):
    defaults = {light[1]: light[0] for light in lights if at_origin(light)}
    kept = []
    for light in lights:
        if not at_origin(light):
            kept.append(light)
        elif defaults[light[1]] == light[0]:
            kept.append(light[:5] + old.NO_FALLOFF + light[7:])
    return kept


def named_skyboxes(data):
    names = texts(data)
    return {number: (text_at(names, name).replace("/", "\\").rsplit("\\", 1)[-1].lower(), flags)
            for number, name, flags in rows(data, SKYBOX_ROW)}


def outlines(tables):
    points = {}
    for _, zone, x, y, order in rows(tables.read("ZoneLightPoint"), ZONE_POINT_ROW):
        points.setdefault(zone, []).append((order, x, y))
    return [(zone, map_id, light, [(x, y) for _, x, y in sorted(points.get(zone, ()))])
            for zone, _, map_id, light in rows(tables.read("ZoneLight"), ZONE_LIGHT_ROW)]


def inside(outline, x, y):
    found = False
    for (from_x, from_y), (to_x, to_y) in zip(outline, outline[1:] + outline[:1]):
        if (from_y > y) != (to_y > y) and x < (to_x - from_x) * (y - from_y) / (to_y - from_y) + from_x:
            found = not found
    return found


def in_any(zones, map_id, x, y):
    return any(map_id == zone[1] and inside(zone[3], x, y) for zone in zones)


class NewWorld:
    def __init__(self, tables, covered):
        self.expansions = {row[0]: row[MAP_EXPANSION] for row in rows(tables.read("Map"), MAP_ROW)}
        self.covered = covered
        self.outlines = outlines(tables)
        self.new_zones = [zone for zone in self.outlines if zone[0] in NEW_ZONES_ON_OLD_MAPS]
        self.reshaped_zones = [zone for zone in self.outlines if zone[0] in RESHAPED_ZONES]

    def is_new_map(self, map_id):
        return map_id not in self.covered

    def in_new_zone(self, map_id, x, y):
        vashjir, across, along = VASHJIR
        if map_id == vashjir and across[0] < x < across[1] and along[0] < y < along[1]:
            return True
        return in_any(self.new_zones, map_id, x, y)

    def replaces_classic(self, map_id, x, y):
        return self.in_new_zone(map_id, x, y) or in_any(self.reshaped_zones, map_id, x, y)

    def takes(self, light):
        if self.is_new_map(light[1]):
            return True
        x, y, _ = old.world_position(light)
        return not old.is_map_wide(light) and self.replaces_classic(light[1], x, y)

    def is_reshaped(self, light):
        x, y, _ = old.world_position(light)
        return not self.is_new_map(light[1]) and not self.in_new_zone(light[1], x, y)

    def light_id(self, light):
        return (RESHAPED_ID_BASE if self.is_reshaped(light) else self.id_base(light[1])) + light[0]

    def id_base(self, map_id):
        pandaria = self.expansions.get(map_id) == MISTS_OF_PANDARIA or map_id in PANDARIA_MAPS
        return PANDARIA_ID_BASE if pandaria else CATACLYSM_ID_BASE


def packed(colour):
    red, green, blue = (min(int(round(channel)), 255) for channel in colour)
    return red << 16 | green << 8 | blue


def dimmed(colour, share):
    return packed(channel * share ** (1.0 / old.DISPLAY_GAMMA) for channel in old.rgb_bytes(colour))


def layer_between(before, after, fraction):
    shown = [(layer, share) for layer, share in ((before, 1.0 - fraction), (after, fraction))
             if layer[old.LAYER_FLAGS] & SELECTED_LAYER_FLAG and layer[old.LAYER_DENSITY] > 0.0]
    if len(shown) < 2:
        layer, share = shown[0] if shown else (before, 1.0)
        return layer[:old.LAYER_DENSITY] + (layer[old.LAYER_DENSITY] * share,) + layer[old.LAYER_DENSITY + 1:]
    mixed = []
    for field, (a, b) in enumerate(zip(before, after)):
        if field == old.LAYER_FLAGS:
            mixed.append(b if fraction > 0.5 else a)
        elif field in PACKED_COLOURS:
            mixed.append(packed(old.Band.mix(old.rgb_bytes(a), old.rgb_bytes(b), fraction)))
        else:
            mixed.append(old.Band.mix(a, b, fraction))
    return tuple(mixed)


def key_between(keys, half_minute):
    before = max((entry for entry in keys if entry[0][0] <= half_minute), default=keys[-1])
    after = min((entry for entry in keys if entry[0][0] > half_minute), default=keys[0])
    span = (after[0][0] - before[0][0]) % old.HALF_MINUTES_PER_DAY
    fraction = (half_minute - before[0][0]) % old.HALF_MINUTES_PER_DAY / span if span else 0.0
    if len(before[1]) != len(after[1]):
        raise SystemExit("a fog key has a layer less than the next")
    direct = packed(old.Band.mix(old.rgb_bytes(before[0][old.KEY_DIRECT]), old.rgb_bytes(after[0][old.KEY_DIRECT]),
                                 fraction))
    return ((half_minute, len(before[1]), 0, direct, NO_GRADING_CURVE),
            [layer_between(a, b, fraction) for a, b in zip(before[1], after[1])])


def with_less_light(layer, sun, fog):
    layer = list(layer)
    layer[LAYER_INTENSITY] *= sun
    for field in FOG_COLOURS:
        layer[field] = dimmed(layer[field], fog)
    return tuple(layer)


class Builder(old.Builder):
    in_water = False
    yards_seen_before = None

    def add_params(self, params_id, classic_params, twin_params, target_params, *rest):
        first_key, first_layer = len(self.keys), len(self.layers)
        super().add_params(params_id, classic_params, twin_params, target_params, *rest)
        if target_params in SUN_AND_FOG_SHARES and not self.in_water:
            self.layers[first_layer:] = [with_less_light(layer, *SUN_AND_FOG_SHARES[target_params])
                                         for layer in self.layers[first_layer:]]
        times = self.client.dimmed_times(target_params)
        keys = [(key, self.layers[key[2]:key[2] + key[1]]) for key in self.keys[first_key:]]
        if not times or not keys:
            return
        known = {key[0] for key, _ in keys}
        keys += [key_between(keys, time) for time in times if time not in known]
        del self.keys[first_key:], self.layers[first_layer:]
        for key, layers in sorted(keys, key=lambda entry: entry[0][0]):
            fog, direct = (self.client.dimming(target_params, band, key[0]) for band in (old.FOG_BAND, old.DIRECT_BAND))
            self.keys.append((*key[:2], len(self.layers), dimmed(key[old.KEY_DIRECT], direct), key[4]))
            for layer in map(list, layers):
                for field in FOG_COLOURS:
                    layer[field] = dimmed(layer[field], fog)
                layer[old.LAYER_DIFFUSE] = dimmed(layer[old.LAYER_DIFFUSE], direct)
                self.layers.append(tuple(layer))
        self.params[params_id] = (params_id, first_key, len(self.keys) - first_key, self.params[params_id][3])

    def density_ratio(self, twin_params, target_params, half_minute):
        seen = self.client.fog_distance(target_params, half_minute)
        if self.yards_seen_before and twin_params == target_params and seen:
            return old.clamped(self.yards_seen_before / seen, old.DENSITY_RATIO_RANGE)
        ratio = super().density_ratio(twin_params, target_params, half_minute)
        return old.clamped(ratio, WATER_DENSITY_RANGE) if self.in_water else ratio

    def slots_of(self, light, template, water_template):
        air = [0 if slot in WATER_SLOTS else params for slot, params in enumerate(light[7:])]
        water = [params if slot in WATER_SLOTS else 0 for slot, params in enumerate(light[7:])]
        above = self.slot_params(light[:7] + tuple(air), template)
        self.in_water = True
        below = self.slot_params(light[:7] + tuple(water), water_template)
        self.in_water = False
        return [one or other for one, other in zip(above, below)]

    def add_zone(self, zone_id, map_id, light_id, points):
        self.zone_lights.append((zone_id, map_id, light_id, *old.OUTLINE_HEIGHT_RANGE, len(self.zone_points),
                                 len(points)))
        self.zone_points.extend(points)


def layers_at(fog, params_id, half_minute):
    keys = fog.keys_of(params_id)
    _, layers = max((entry for entry in keys if entry[0][0] <= half_minute), default=keys[-1],
                    key=lambda entry: entry[0][0])
    return [layer for layer in layers if layer[old.LAYER_FLAGS] & SELECTED_LAYER_FLAG and layer[old.LAYER_DENSITY] > 0]


def hidden_in_water(layers, height):
    thickness = 0.0
    for layer in layers:
        base = height if layer[old.LAYER_FLAGS] & old.RELATIVE_HEIGHTS_FLAG else 0.0
        over = max(height - base - layer[old.LAYER_UPPER_HEIGHT], 0.0) * max(layer[LAYER_UPPER_FALLOFF], 0.0)
        under = max(base + layer[old.LAYER_LOWER_HEIGHT] - height, 0.0) * max(layer[LAYER_LOWER_FALLOFF], 0.0)
        yards = max(USUAL_WATER_YARDS - max(layer[LAYER_START], 0.0), 0.0)
        thickness += layer[old.LAYER_DENSITY] * yards * math.exp(-DENSITY_SCALE * (over + under))
    return 1.0 - math.exp(-DENSITY_SCALE * thickness)


def brightness_in_water(layers):
    density = sum(layer[old.LAYER_DENSITY] for layer in layers)
    return sum(old.luminance(old.linear(old.rgb_bytes(layer[old.LAYER_EMISSIVE]))) * layer[LAYER_INTENSITY] *
               layer[old.LAYER_DENSITY] for layer in layers) / density if density else 0.0


def is_usual_water(fog, light):
    by_day, by_night = (layers_at(fog, light[7 + CLEAR_WATER_SLOT], moment) for moment in (NOON, NIGHT))
    hides = hidden_in_water(by_day, light[4] - USUAL_WATER_DEPTH)
    day, night = brightness_in_water(by_day), brightness_in_water(by_night)
    return (USUAL_WATER_HIDES[0] <= hides <= USUAL_WATER_HIDES[1] and
            USUAL_WATER_BRIGHTNESS[0] <= day <= USUAL_WATER_BRIGHTNESS[1] and night <= day)


def water_templates(pool, fog, client):
    return [(classic, twin, client.signature(twin[7 + CLEAR_WATER_SLOT])) for classic, twin, _ in pool
            if fog.has_fog(classic[7 + CLEAR_WATER_SLOT]) and client.has_lighting(twin[7 + CLEAR_WATER_SLOT]) and
            is_usual_water(fog, classic)]


def with_fog_in_storms(light, general, fog):
    slots = list(light)
    for slot in range(7, len(slots)):
        if not fog.has_fog(slots[slot]):
            slots[slot] = general[slot]
    return tuple(slots)


def continued_template(fog, client, number):
    classic, twin = ({light[0]: light for light in lights}[number] for lights in (fog.lights, client.lights))
    stormy = STORMS_OF_ANOTHER.get(number)
    general, general_twin = (next(light for light in lights if light[1] == classic[1] and
                                  (light[0] == stormy if stormy else wide(light)))
                             for lights, wide in ((fog.lights, old.is_map_wide_classic),
                                                  (client.lights, old.is_map_wide)))
    storms = with_fog_in_storms(classic, general, fog)
    twins = tuple(ours if storms[index] == classic[index] else other
                  for index, (ours, other) in enumerate(zip(twin, general_twin)))
    return storms, twins, ()


def with_slot(light, slot, params):
    return light[:7 + slot] + (params,) + light[8 + slot:]


def with_storm_of_the_place(light, template):
    classic, twin = template[:2]
    if light[0] in SAME_IN_STORMS:
        classic, twin = (with_slot(one, old.STORM_SLOT, one[7 + old.CLEAR_SLOT]) for one in (classic, twin))
    elif light[0] in INSIDE_THOUSAND_NEEDLES:
        twin = with_slot(twin, old.STORM_SLOT, light[7 + old.STORM_SLOT])
    return classic, twin, template[2]


def continued_water(fog, light, template):
    classic, twin = template[:2]
    slot = 7 + CLEAR_WATER_SLOT
    return fog.has_fog(classic[slot]) and twin[slot] == light[slot]


def borrowed_lights(lights, zones):
    known = {light[0]: light for light in lights}
    wanted = {(zone[2], zone[1]) for zone in zones if known[zone[2]][1] != zone[1]}
    return {(light, map_id): (BORROWED_ID_STEP * (index + 1) + light, map_id, *BORROWED_POSITION, *old.NO_FALLOFF,
                              *known[light][7:])
            for index, (light, map_id) in enumerate(sorted(wanted))}


def check(builder):
    ids = [light[0] for light in builder.lights]
    if len(set(ids)) != len(ids):
        raise SystemExit("two lights share a number")
    if any(zone[2] not in set(ids) for zone in builder.zone_lights):
        raise SystemExit("an outline has no light")
    if any(slot and slot not in builder.params for light in builder.lights if light[0] >= RESHAPED_ID_BASE
           for slot in light[7:]):
        raise SystemExit("a new light has no light params")


def convert(fog, client, world):
    pool = old.templates(fog, client)
    if not pool:
        raise SystemExit("no Classic light with fog has a twin in the client's Light table")
    water_pool = water_templates(pool, fog, client)
    continued = {number: continued_template(fog, client, classic) for number, classic in CONTINUED_LIGHTS.items()}
    replaced = [light[0] for light in fog.lights if light[0] < old.GENERATED_ID_BASE and
                not old.is_map_wide_classic(light) and world.replaces_classic(light[1], light[2], light[3])]
    fog.lights = [light for light in fog.lights if light[0] not in replaced]
    dropped_zones = [zone[0] for zone in fog.zone_lights if zone[2] in replaced]
    fog.zone_lights = [zone for zone in fog.zone_lights if zone[2] not in replaced]
    builder = Builder(fog, client, CATACLYSM_ID_BASE)
    added = {}
    chosen = []
    zones = [zone for zone in world.outlines if len(zone[3]) >= LEAST_OUTLINE_POINTS and
             (world.is_new_map(zone[1]) or zone in world.new_zones + world.reshaped_zones)]
    borrowed = borrowed_lights(client.lights, zones)
    for light in sorted(client.lights + list(borrowed.values()), key=world.is_reshaped):
        clear = light[7 + old.CLEAR_SLOT]
        if not world.takes(light) or not client.has_lighting(clear):
            continue
        continues = world.is_reshaped(light) and light[0] in continued
        in_azshara = continues and light[0] == AZSHARA_LIGHT
        template = continued[light[0]] if continues else old.nearest_template(pool, client.signature(clear))
        template = with_storm_of_the_place(light, template)
        builder.yards_seen_before = AZSHARA_YARDS_SEEN_BEFORE if in_azshara else None
        builder.id_base = CATACLYSM_ID_BASE
        water = light[7 + CLEAR_WATER_SLOT]
        water = water if client.has_lighting(water) else clear
        keeps_water = continues and not in_azshara and continued_water(fog, light, template)
        water_template = template if keeps_water else old.nearest_template(water_pool, client.signature(water))
        slots = builder.slots_of(light, template, water_template)
        start, end = (value / old.CLIENT_UNITS_PER_YARD for value in light[5:7])
        light_id = world.light_id(light)
        added[light[:2]] = light_id
        builder.lights.append((light_id, light[1], *old.world_position(light), start, end, *slots))
        chosen.append((light, template[0][0], client.keeps_sun(clear, light[1])))
    for zone, map_id, light, points in zones:
        key = borrowed[light, map_id][:2] if (light, map_id) in borrowed else (light, map_id)
        builder.add_zone(world.id_base(map_id) + zone, map_id, added[key], points)
    check(builder)
    return builder.blob(), chosen, zones, replaced, dropped_zones, len(pool)


def main():
    parser = argparse.ArgumentParser(description=DESCRIPTION)
    parser.add_argument("fogdata", type=Path, help="data/fogdata.bin of the 3.3.5a build")
    parser.add_argument("client", type=Path, help="Data folder of the 5.4.8 client")
    parser.add_argument("output", type=Path)
    parser.add_argument("--nights", type=Path, help="archive with a darker LightData.dbc, such as patch-N.mpq")
    parser.add_argument("--list", action="store_true", help="print the Classic light each new light takes after")
    arguments = parser.parse_args()
    fog = old.FogData(arguments.fogdata.read_bytes(), CATACLYSM_ID_BASE)
    tables = ClientTables(arguments.client)
    nights = MpqArchive(str(arguments.nights)).read(LIGHT_DATA_FILE)[0] if arguments.nights else None
    client = ClientLighting(tables, fog.band_probes, nights)
    world = NewWorld(tables, old.classic_maps(fog))
    kept = len(fog.lights)
    blob, chosen, zones, replaced, dropped_zones, templates = convert(fog, client, world)
    arguments.output.write_bytes(blob)
    maps = Counter(light[1] for light, _, _ in chosen)
    print("%d lights kept, %d Classic lights inside new zones replaced: %s, with the Classic outlines %s"
          % (kept - len(replaced), len(replaced), " ".join(map(str, sorted(replaced))),
             " ".join(map(str, dropped_zones)) or "none"))
    print("%d lights added on %d maps from %d of %d templates, %d of them without a sun, %d zone outlines, %d bytes"
          % (len(chosen), len(maps), len({template for _, template, _ in chosen}), templates,
             sum(not sun for _, _, sun in chosen), len(zones), len(blob)))
    if arguments.list:
        for light, template, sun in chosen:
            print("map %d light %d <- %d%s" % (light[1], light[0], template, "" if sun else ", no sun"))


if __name__ == "__main__":
    main()
