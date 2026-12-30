import argparse
import struct
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import convert_client_lights as old
from build_lamps import client_files, locale_files, text_at

DESCRIPTION = ("Add fog lights for the maps and zones of Cataclysm and Mists of Pandaria to a fogdata.bin, placed and "
               "coloured by the 5.4.8 client's own light tables, with the layers of the Classic light whose lighting "
               "in the 5.4.8 client is most alike. The lights already in the file stay as they are, except the Classic "
               "ones inside the zones that Cataclysm added to the old continents.")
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
CATACLYSM_ID_BASE = 3000000
PANDARIA_ID_BASE = 4000000
MISTS_OF_PANDARIA = 4
PANDARIA_MAPS = frozenset({860})
EASTERN_KINGDOMS = 0
KALIMDOR = 1
NEW_ZONES_ON_OLD_MAPS = (147, 155, 156, 157, 237, 323)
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


class ClientLighting(old.ClientLighting):
    def __init__(self, tables, band_probes):
        self.lights = placed(rows(tables.read("Light"), LIGHT_ROW))
        self.band_probes = band_probes
        self.light_params = {row[0]: row for row in rows(tables.read("LightParams"), LIGHT_PARAMS_ROW)}
        self.skyboxes = named_skyboxes(tables.read("LightSkybox"))
        self.moments = {}
        for row in rows(tables.read("LightData"), LIGHT_DATA_ROW):
            self.moments.setdefault(row[1], []).append(row)
        for moments in self.moments.values():
            moments.sort(key=lambda row: row[2])
        self.bands = {}

    def band(self, params_id, key, value_of):
        name = params_id, key
        if name not in self.bands:
            moments = self.moments.get(params_id, ())
            self.bands[name] = old.Band([row[2] for row in moments], [value_of(row) for row in moments])
        return self.bands[name]

    def int_band(self, params_id, band):
        found = self.band(params_id, band, lambda row: old.rgb_bytes(row[DATA_COLOURS + DATA_BANDS[band]]))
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


class NewWorld:
    def __init__(self, tables, covered):
        self.expansions = {row[0]: row[MAP_EXPANSION] for row in rows(tables.read("Map"), MAP_ROW)}
        self.covered = covered
        self.outlines = outlines(tables)
        self.new_zones = [zone for zone in self.outlines if zone[0] in NEW_ZONES_ON_OLD_MAPS]

    def is_new_map(self, map_id):
        return map_id not in self.covered

    def in_new_zone(self, map_id, x, y):
        vashjir, across, along = VASHJIR
        if map_id == vashjir and across[0] < x < across[1] and along[0] < y < along[1]:
            return True
        return any(map_id == zone[1] and inside(zone[3], x, y) for zone in self.new_zones)

    def takes(self, light):
        if self.is_new_map(light[1]):
            return True
        x, y, _ = old.world_position(light)
        return not old.is_map_wide(light) and self.in_new_zone(light[1], x, y)

    def id_base(self, map_id):
        pandaria = self.expansions.get(map_id) == MISTS_OF_PANDARIA or map_id in PANDARIA_MAPS
        return PANDARIA_ID_BASE if pandaria else CATACLYSM_ID_BASE


class Builder(old.Builder):
    def add_zone(self, zone_id, map_id, light_id, points):
        self.zone_lights.append((zone_id, map_id, light_id, *old.OUTLINE_HEIGHT_RANGE, len(self.zone_points),
                                 len(points)))
        self.zone_points.extend(points)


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
    if any(slot and slot not in builder.params for light in builder.lights if light[0] >= CATACLYSM_ID_BASE
           for slot in light[7:]):
        raise SystemExit("a new light has no light params")


def convert(fog, client, world):
    pool = old.templates(fog, client)
    if not pool:
        raise SystemExit("no Classic light with fog has a twin in the client's Light table")
    replaced = [light[0] for light in fog.lights if light[0] < old.GENERATED_ID_BASE and
                not old.is_map_wide_classic(light) and world.in_new_zone(light[1], light[2], light[3])]
    fog.lights = [light for light in fog.lights if light[0] not in replaced]
    dropped_zones = [zone[0] for zone in fog.zone_lights if zone[2] in replaced]
    fog.zone_lights = [zone for zone in fog.zone_lights if zone[2] not in replaced]
    builder = Builder(fog, client, CATACLYSM_ID_BASE)
    added = {}
    chosen = []
    zones = [zone for zone in world.outlines if len(zone[3]) >= LEAST_OUTLINE_POINTS and
             (world.is_new_map(zone[1]) or zone in world.new_zones)]
    borrowed = borrowed_lights(client.lights, zones)
    for light in client.lights + list(borrowed.values()):
        clear = light[7 + old.CLEAR_SLOT]
        if not world.takes(light) or not client.has_lighting(clear):
            continue
        template = old.nearest_template(pool, client.signature(clear))
        builder.id_base = CATACLYSM_ID_BASE
        slots = builder.slot_params(light, template)
        start, end = (value / old.CLIENT_UNITS_PER_YARD for value in light[5:7])
        light_id = world.id_base(light[1]) + light[0]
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
    parser.add_argument("--list", action="store_true", help="print the Classic light each new light takes after")
    arguments = parser.parse_args()
    fog = old.FogData(arguments.fogdata.read_bytes(), CATACLYSM_ID_BASE)
    tables = ClientTables(arguments.client)
    client = ClientLighting(tables, fog.band_probes)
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
