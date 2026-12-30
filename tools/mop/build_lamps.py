import argparse
import math
import re
import struct
import sys
import time
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from model_glow import lamp_light
from mpq_archive import MpqArchive, PatchedFiles

DESCRIPTION = ("Write lampdata.bin: the lamps of every map of the 5.4.8 client, placed by its own map files, with the "
               "lights that the models of a 3.3.5 client carry and those of the 5.4.8 client do not. A lamp model "
               "that 3.3.5 does not know is lit where its own flame or glow is.")
FILE_MAGIC = b"LMP1"
CLIENT_ARCHIVES = ("world", "world2", "model", "misc", "expansion1", "expansion2", "expansion3", "expansion4",
                   "alternate", "art", "base-win", "texture", "itemtexture")
MAP_ORIGIN = 17066.666
MAP_TILES = 64
MODEL_MAGIC = b"MD20"
MODEL_LIGHTS = 0x108
MODEL_LIGHT_SIZE = 0x9C
LIGHT_POSITION = 0x04
LIGHT_COLOUR = 0x38
LIGHT_INTENSITY = 0x4C
LIGHT_SHOWN = 0x88
POINT_LIGHT = 1
WHOLE_SCALE = 1024.0
DOODAD_SIZE = 40
DOODAD_SET_SIZE = 32
MODEL_PLACEMENT_SIZE = 36
BUILDING_PLACEMENT_SIZE = 64
GROUP_HEADER = 68
GROUP_FLAGS = 8
OUTDOOR_GROUP = 0x48
LAMP_INDOORS = 1
SAME_LAMP_YARDS = 0.05
NOT_SCENERY = re.compile(r"(?i)^(creature|character|item|spells|interface)\\")

files = None
lit_models = None
chosen_lights = {}


def track_mean(model, offset, channels):
    count, lists = struct.unpack_from("<II", model, offset + 12)
    if not count or lists + 8 > len(model):
        return None
    values, start = struct.unpack_from("<II", model, lists)
    if not values or start + values * channels * 4 > len(model):
        return None
    numbers = struct.unpack_from("<%df" % (values * channels), model, start)
    return [sum(numbers[channel::channels]) / values for channel in range(channels)]


def track_hidden(model, offset):
    count, lists = struct.unpack_from("<II", model, offset + 12)
    if not count or lists + 8 > len(model):
        return False
    values, start = struct.unpack_from("<II", model, lists)
    return bool(values) and start + values <= len(model) and not any(model[start : start + values])


def point_lights(model):
    found = []
    if model is None or model[:4] != MODEL_MAGIC:
        return found
    count, start = struct.unpack_from("<II", model, MODEL_LIGHTS)
    for index in range(count):
        light = start + index * MODEL_LIGHT_SIZE
        if struct.unpack_from("<H", model, light)[0] != POINT_LIGHT or track_hidden(model, light + LIGHT_SHOWN):
            continue
        colour = track_mean(model, light + LIGHT_COLOUR, 3) or [1.0, 1.0, 1.0]
        intensity = (track_mean(model, light + LIGHT_INTENSITY, 1) or [1.0])[0]
        colour = [max(channel * intensity, 0.0) for channel in colour]
        if max(colour) > 0.0:
            found.append((struct.unpack_from("<3f", model, light + LIGHT_POSITION), colour))
    return found


def model_name(name):
    return re.sub(r"(?i)\.(mdx|mdl)$", ".M2", name.replace("/", "\\")).upper()


def lit_models_in(path):
    try:
        archive = MpqArchive(path)
        listing, _ = archive.read("(listfile)")
    except ValueError as problem:
        return {}, "%s skipped: %s" % (Path(path).name, problem)
    found = {}
    for name in (listing or b"").decode("latin1").replace("\r", "").split("\n"):
        if name.lower().endswith(".m2") and not NOT_SCENERY.match(name):
            found[model_name(name)] = point_lights(archive.read(name)[0])
    return found, "%s: %d of %d models have lights" % (Path(path).name, sum(map(bool, found.values())), len(found))


def chunks(data):
    position = 0
    while position + 8 <= len(data):
        size = struct.unpack_from("<I", data, position + 4)[0]
        yield data[position : position + 4][::-1], data[position + 8 : position + 8 + size]
        position += 8 + size


def text_at(data, offset):
    return data[offset : data.index(b"\0", offset)].decode("latin1")


def multiply(first, second):
    return [[sum(first[row][k] * second[k][column] for k in range(3)) for column in range(3)] for row in range(3)]


def turn(axis, degrees):
    cosine, sine = math.cos(math.radians(degrees)), math.sin(math.radians(degrees))
    if axis == "x":
        return [[1, 0, 0], [0, cosine, -sine], [0, sine, cosine]]
    if axis == "y":
        return [[cosine, 0, sine], [0, 1, 0], [-sine, 0, cosine]]
    return [[cosine, -sine, 0], [sine, cosine, 0], [0, 0, 1]]


def placement(position, rotation, scale):
    matrix = multiply(multiply(turn("y", rotation[1] - 270.0), turn("z", -rotation[0])), turn("x", rotation[2] - 90.0))

    def place(point):
        moved = [sum(matrix[row][k] * point[k] for k in range(3)) * scale for row in range(3)]
        return (MAP_ORIGIN - position[2] + moved[2], MAP_ORIGIN - position[0] + moved[0], position[1] + moved[1])

    return place


def turned(quaternion, point):
    x, y, z, w = quaternion
    cross = (y * point[2] - z * point[1] + w * point[0], z * point[0] - x * point[2] + w * point[1],
             x * point[1] - y * point[0] + w * point[2])
    return (point[0] + 2 * (y * cross[2] - z * cross[1]), point[1] + 2 * (z * cross[0] - x * cross[2]),
            point[2] + 2 * (x * cross[1] - y * cross[0]))


def missing_lights(name):
    if name in lit_models and not lit_models[name] or NOT_SCENERY.match(name):
        return []
    model = files.read(name)
    if point_lights(model):
        return []
    return lit_models[name] if name in lit_models else lamp_light(name, model, files.read)


def lamps_of(name):
    name = model_name(name)
    if name not in chosen_lights:
        chosen_lights[name] = missing_lights(name)
    return chosen_lights[name]


def doodads_by_room(name, groups):
    outdoors, indoors = set(), set()
    for index in range(groups):
        data = files.read("%s_%03d.wmo" % (name[:-4], index))
        body = dict(chunks(data)).get(b"MOGP") if data else None
        if body is None:
            continue
        outdoor = struct.unpack_from("<I", body, GROUP_FLAGS)[0] & OUTDOOR_GROUP
        listed = dict(chunks(body[GROUP_HEADER:])).get(b"MODR", b"")
        (outdoors if outdoor else indoors).update(struct.unpack("<%dH" % (len(listed) // 2), listed))
    return outdoors, indoors


def building_lamps(name):
    parts = dict(chunks(files.read(name) or b""))
    names = parts.get(b"MODN", b"")
    sets = parts.get(b"MODS", b"")
    doodads = parts.get(b"MODD", b"")
    found = []
    for index in range(len(sets) // DOODAD_SET_SIZE):
        start, count = struct.unpack_from("<II", sets, index * DOODAD_SET_SIZE + 20)
        lamps = []
        for doodad in range(start, min(start + count, len(doodads) // DOODAD_SIZE)):
            fields = struct.unpack_from("<I3f4ff", doodads, doodad * DOODAD_SIZE)
            model = text_at(names, fields[0] & 0xFFFFFF)
            for point, colour in lamps_of(model):
                offset = turned(fields[4:8], [axis * fields[8] for axis in point])
                lamps.append((doodad, [a + b for a, b in zip(fields[1:4], offset)], colour, model_name(model)))
        found.append(lamps)
    if any(found):
        outdoors, indoors = doodads_by_room(name, struct.unpack_from("<I", parts[b"MOHD"], 4)[0])
        found = [[(*lamp, 0 if doodad in outdoors else LAMP_INDOORS) for doodad, *lamp in lamps
                  if doodad in outdoors or doodad in indoors] for lamps in found]
    return found


def placed_buildings(names, starts, placements):
    found = []
    for offset in range(0, len(placements) - BUILDING_PLACEMENT_SIZE + 1, BUILDING_PLACEMENT_SIZE):
        fields = struct.unpack_from("<II6f6f4H", placements, offset)
        name = text_at(names, starts[fields[0]] if starts else 0).upper()
        found.append((name, "b%d" % fields[1], fields[2:5], fields[5:8], fields[15]))
    return found


def lamps_of_building(placed, sets):
    name, number, position, rotation, doodad_set = placed
    place = placement(position, rotation, 1.0)
    return [(number, place(point), *rest) for chosen in sorted({0, doodad_set}) if chosen < len(sets[name])
            for point, *rest in sets[name][chosen]]


def lamps_in(job):
    directory, tile = job
    if tile is None:
        parts = dict(chunks(files.read("World\\Maps\\%s\\%s.wdt" % (directory, directory)) or b""))
        return job, [], placed_buildings(parts.get(b"MWMO", b""), None, parts.get(b"MODF", b"")), None
    data = files.read("World\\Maps\\%s\\%s_%d_%d_obj0.adt" % (directory, directory, *tile))
    if data is None:
        return job, [], [], None
    parts = dict(chunks(data))
    found = []
    starts = struct.unpack("<%dI" % (len(parts[b"MMID"]) // 4), parts[b"MMID"])
    placements = parts.get(b"MDDF", b"")
    for offset in range(0, len(placements), MODEL_PLACEMENT_SIZE):
        fields = struct.unpack_from("<II6f2H", placements, offset)
        model = text_at(parts[b"MMDX"], starts[fields[0]])
        lights = lamps_of(model)
        if lights:
            place = placement(fields[2:5], fields[5:8], fields[8] / WHOLE_SCALE)
            found += [("m%d" % fields[1], place(point), colour, model_name(model), 0) for point, colour in lights]
    starts = struct.unpack("<%dI" % (len(parts[b"MWID"]) // 4), parts[b"MWID"])
    return job, found, placed_buildings(parts[b"MWMO"], starts, parts.get(b"MODF", b"")), None


def lamps_in_guarded(job):
    try:
        return lamps_in(job)
    except (ValueError, KeyError, IndexError, struct.error) as problem:
        return job, [], [], "%s %s: %r" % (job[0], job[1], problem)


def building_lamps_guarded(name):
    try:
        return name, building_lamps(name), None
    except (ValueError, KeyError, IndexError, struct.error) as problem:
        return name, [], "%s: %r" % (name, problem)


def opened(paths):
    archives = []
    for path in paths:
        try:
            archives.append(MpqArchive(str(path)))
        except ValueError as problem:
            print("skipped", problem)
    return archives


def client_files(folder):
    originals = [path for path in sorted(folder.glob("*.MPQ")) if path.stem.lower() in CLIENT_ARCHIVES]
    return PatchedFiles(opened(originals), opened(sorted(folder.glob("wow-update-base-*.MPQ"))))


def locale_files(folder):
    paths = sorted(folder.glob("*/*.MPQ"))
    originals = [path for path in paths if re.match(r"(?i)locale-", path.name)]
    return PatchedFiles(opened(originals), opened([path for path in paths if path.name.lower().startswith("wow-upd")]))


def map_directories(tables):
    table = tables.read("DBFilesClient\\Map.dbc")
    records, _, size, _ = struct.unpack_from("<4I", table, 4)
    texts = table[20 + records * size :]
    rows = (struct.unpack_from("<2I", table, 20 + index * size) for index in range(records))
    return [(number, text_at(texts, name)) for number, name in rows]


def jobs_for(directory):
    parts = dict(chunks(files.read("World\\Maps\\%s\\%s.wdt" % (directory, directory)) or b""))
    tiles = parts.get(b"MAIN", b"")
    jobs = [(directory, None)] if parts.get(b"MODF") else []
    for index in range(len(tiles) // 8):
        if struct.unpack_from("<I", tiles, index * 8)[0] & 1:
            jobs.append((directory, (index % MAP_TILES, index // MAP_TILES)))
    return jobs


def start_worker(shared_files, shared_models):
    global files, lit_models
    files, lit_models = shared_files, shared_models


def distinct(lamps):
    seen = set()
    kept = []
    for lamp in sorted(lamps):
        key = tuple(round(value / SAME_LAMP_YARDS) for value in lamp[1])
        if key not in seen:
            seen.add(key)
            kept.append(lamp)
    return kept


def write_lamps(path, maps):
    kept = {number: lamps for number, lamps in maps.items() if lamps}
    with open(path, "wb") as out:
        out.write(FILE_MAGIC + struct.pack("<I", len(kept)))
        for number, lamps in sorted(kept.items()):
            out.write(struct.pack("<II", number, len(lamps)))
        for _, lamps in sorted(kept.items()):
            for _, point, colour, _, flags in lamps:
                out.write(struct.pack("<6fI", *point, *colour, flags))


def main():
    parser = argparse.ArgumentParser(description=DESCRIPTION)
    parser.add_argument("client", type=Path, help="Data folder of the 5.4.8 client")
    parser.add_argument("lit_client", type=Path, help="Data folder of the 3.3.5a client whose models carry the lights")
    parser.add_argument("output", type=Path)
    parser.add_argument("--map", action="append", help="only this map directory")
    parser.add_argument("--jobs", type=int, default=8)
    arguments = parser.parse_args()
    started = time.time()

    global files, lit_models
    files = client_files(arguments.client)
    lit_models = {}
    archives = sorted(arguments.lit_client.glob("*.[Mm][Pp][Qq]"), key=lambda path: path.stem.lower())
    with ProcessPoolExecutor(arguments.jobs) as pool:
        for found, note in pool.map(lit_models_in, map(str, archives)):
            lit_models.update(found)
            if "models" in note and not note.endswith("of 0 models have lights") or "skipped" in note:
                print(" ", note)
    print("%d of %d models of the 3.3.5a client have lights, %.1f s"
          % (sum(map(bool, lit_models.values())), len(lit_models), time.time() - started))

    numbers = {directory: number for number, directory in map_directories(locale_files(arguments.client))}
    if arguments.map:
        numbers = {name: number for name, number in numbers.items() if name in arguments.map}
    jobs = [job for directory in numbers for job in jobs_for(directory)]
    print("%d maps, %d tiles, %.1f s" % (len(numbers), len(jobs), time.time() - started))
    maps = {number: [] for number in numbers.values()}
    placed = {number: set() for number in numbers.values()}
    problems = []
    with ProcessPoolExecutor(arguments.jobs, initializer=start_worker, initargs=(files, lit_models)) as pool:
        for (directory, _), lamps, standing, problem in pool.map(lamps_in_guarded, jobs, chunksize=8):
            maps[numbers[directory]] += lamps
            placed[numbers[directory]].update(standing)
            problems += [problem] if problem else []
        sets = {}
        names = sorted({building[0] for standing in placed.values() for building in standing})
        for name, lamps, problem in pool.map(building_lamps_guarded, names, chunksize=4):
            sets[name] = lamps
            problems += [problem] if problem else []
    print("%d buildings, %.1f s" % (len(sets), time.time() - started))
    for number, standing in placed.items():
        for building in standing:
            maps[number] += lamps_of_building(building, sets)
    maps = {number: distinct(lamps) for number, lamps in maps.items()}
    write_lamps(arguments.output, maps)

    names = {number: directory for directory, number in numbers.items()}
    for number, lamps in sorted(maps.items(), key=lambda entry: -len(entry[1]))[:12]:
        print("  %-24s %6d lamps" % (names[number], len(lamps)))
    lamps_by_model = Counter(lamp[3] for lamps in maps.values() for lamp in lamps)
    print("most used:", ", ".join("%s %d" % (name.split("\\")[-1], count)
                                  for name, count in lamps_by_model.most_common(12)))
    derived = sum(count for name, count in lamps_by_model.items() if name not in lit_models)
    print("%d lamps lit by their own look, of %d models" % (derived, len(lamps_by_model.keys() - lit_models.keys())))
    indoors = sum(lamp[4] for lamps in maps.values() for lamp in lamps)
    print("%d lamps on %d maps, %d of them indoors, %d bytes, %d problems, %.1f s"
          % (sum(lamps_by_model.values()), sum(map(bool, maps.values())), indoors, arguments.output.stat().st_size,
             len(problems), time.time() - started))
    for problem in problems[:10]:
        print("  problem:", problem)


if __name__ == "__main__":
    main()
