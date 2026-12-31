import argparse
import re
import struct
import sys
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import build_lamps as world

DESCRIPTION = ("Add the inland water of the zones of Cataclysm and Mists of Pandaria to a watertypes.bin, chunk by "
               "chunk from the 5.4.8 client's own map files. The chunks already in the file stay as they are.")
FILE_MAGIC = b"VWT1"
FILE_VERSION = 1
FILE_HEADER = "<4s3I"
RECORD = "<2I"
MAP_SHIFT = 20
ROW_SHIFT = 14
COLUMN_SHIFT = 8
CHUNKS_PER_TILE = 16
CHUNK_AREA = 0x34
WATER_HEADER = "<3I"
WATER_LAYER = "<2H"
WATER_LAYER_SIZE = 24
INLAND_LIQUIDS = (1, 5, 9, 13, 17, 301, 689)
AREA_ROWS = 20
AREA_PARENT = 2
AREA_NAME = 10

LAKE = 1240
RIVER = 1288
SWAMP = 1297
CLEAR_WATER = 1319
BIG_LAKE = 1325
JUNGLE = 1337
CLEAR_LAKE = 1343

NEW_MAPS = {"LostIsles": 648, "Gilneas2": 654, "NewRaceStartZone": 860, "HawaiiMainLand": 870,
            "MoguIslandDailyArea": 1064}
OLD_MAPS = {"Azeroth": 0, "Kalimdor": 1}
NEW_ZONES_ON_OLD_MAPS = {616: "Hyjal", 4706: "Ruins of Gilneas", 4922: "Twilight Highlands", 5034: "Uldum"}
REST_OF_OLD_ZONES = {357: JUNGLE, 490: SWAMP}
CLEAR_ZONES = {616: "Hyjal", 5785: "The Jade Forest", 5840: "Vale of Eternal Blossoms", 5841: "Kun-Lai Summit",
               6138: "Dread Wastes", 6661: "Isle of Giants", 6757: "Timeless Isle"}
LAKE_NAME = re.compile(r"Lake|Loch|Mere$|Dam$|SingingPools")
RIVER_NAME = re.compile(r"River|Stream|Falls")


def areas(tables):
    table = tables.read("DBFilesClient\\AreaTable.dbc")
    records, _, size, _ = struct.unpack_from("<4I", table, 4)
    texts = table[AREA_ROWS + records * size:]
    parents, names = {}, {}
    for index in range(records):
        row = struct.unpack_from("<%dI" % (size // 4), table, AREA_ROWS + index * size)
        parents[row[0]] = row[AREA_PARENT]
        names[row[0]] = world.text_at(texts, row[AREA_NAME])
    return parents, names


def zone_of(area, parents):
    seen = set()
    while parents.get(area) and area not in seen:
        seen.add(area)
        area = parents[area]
    return area


def inland_chunks(job):
    directory, tile = job
    if tile is None:
        return directory, []
    data = world.files.read("World\\Maps\\%s\\%s_%d_%d.adt" % (directory, directory, *tile))
    parts = list(world.chunks(data)) if data else []
    water = next((part for name, part in parts if name == b"MH2O"), None)
    if not water:
        return directory, []
    found = []
    lands = [part for name, part in parts if name == b"MCNK"]
    for index, land in enumerate(lands):
        layers, count, _ = struct.unpack_from(WATER_HEADER, water, index * struct.calcsize(WATER_HEADER))
        liquids = [struct.unpack_from(WATER_LAYER, water, layers + layer * WATER_LAYER_SIZE)[0]
                   for layer in range(count)]
        if any(liquid in INLAND_LIQUIDS for liquid in liquids):
            found.append((tile, index, struct.unpack_from("<I", land, CHUNK_AREA)[0]))
    return directory, found


def type_of(zone, name):
    lake, river = LAKE_NAME.search(name), RIVER_NAME.search(name)
    if zone in CLEAR_ZONES:
        return CLEAR_LAKE if lake else CLEAR_WATER
    return BIG_LAKE if lake else RIVER if river else LAKE


def chosen_type(directory, zone, name):
    if directory in OLD_MAPS and zone not in NEW_ZONES_ON_OLD_MAPS:
        return REST_OF_OLD_ZONES.get(zone)
    return type_of(zone, name)


def key_of(map_id, tile, chunk):
    return map_id << MAP_SHIFT | tile[1] << ROW_SHIFT | tile[0] << COLUMN_SHIFT | chunk


def read_types(path):
    data = path.read_bytes()
    magic, version, size, count = struct.unpack_from(FILE_HEADER, data)
    if magic != FILE_MAGIC or version != FILE_VERSION or size != len(data):
        raise SystemExit("%s is not a water type file" % path)
    return dict(struct.iter_unpack(RECORD, data[struct.calcsize(FILE_HEADER):])), count


def write_types(path, types):
    body = b"".join(struct.pack(RECORD, key, types[key]) for key in sorted(types))
    size = struct.calcsize(FILE_HEADER) + len(body)
    path.write_bytes(struct.pack(FILE_HEADER, FILE_MAGIC, FILE_VERSION, size, len(types)) + body)


def main():
    parser = argparse.ArgumentParser(description=DESCRIPTION)
    parser.add_argument("client", type=Path, help="the Data folder of the 5.4.8 client")
    parser.add_argument("source", type=Path, help="watertypes.bin of the old world")
    parser.add_argument("target", type=Path)
    parser.add_argument("--jobs", type=int, default=12)
    arguments = parser.parse_args()

    types, count = read_types(arguments.source)
    parents, names = areas(world.locale_files(arguments.client))
    world.files = world.client_files(arguments.client)
    numbers = {**OLD_MAPS, **NEW_MAPS}
    jobs = [job for directory in numbers for job in world.jobs_for(directory)]
    added = Counter()
    with ProcessPoolExecutor(arguments.jobs, initializer=world.start_worker, initargs=(world.files, None)) as pool:
        for directory, found in pool.map(inland_chunks, jobs, chunksize=8):
            for tile, chunk, area in found:
                zone = zone_of(area, parents)
                liquid = chosen_type(directory, zone, names.get(area, ""))
                key = key_of(numbers[directory], tile, chunk)
                if liquid and key not in types:
                    types[key] = liquid
                    added[names.get(zone, str(zone)), liquid] += 1
    write_types(arguments.target, types)
    print("%d chunks were there, %d added" % (count, len(types) - count))
    for (zone, liquid), chunks in sorted(added.items()):
        print("%-26s %d  %d" % (zone, liquid, chunks))


if __name__ == "__main__":
    main()
