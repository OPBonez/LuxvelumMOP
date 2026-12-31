import argparse
import math
import struct
import sys
from collections import Counter, defaultdict, deque
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import build_lamps as world
from convert_new_waters import (INLAND_LIQUIDS, NEW_MAPS, NEW_ZONES_ON_OLD_MAPS, OLD_MAPS, areas, zone_of)

DESCRIPTION = ("Add the rivers of the zones of Cataclysm and Mists of Pandaria to a waterflow.bin. The course comes "
               "from the 5.4.8 client's own water and ground: from the high end or the fall that feeds a river to the "
               "next lower water or the sea, faster where the river is narrow or steep. What the file already holds "
               "stays as it is.")
SEA_LIQUIDS = (2, 6, 10, 14)
CHUNK_AREA = 0x34
CHUNK_HEIGHT = 0x70
CHUNK_PARTS = 0x80
WATER_HEADER = "<3I"
WATER_LAYER = "<2H2f4B2I"
WATER_LAYER_SIZE = 24
GROUND_ROW = 17
GROUND_INNER = 9
CELLS = 8
TILE_CELLS = 128
CELL_YARDS = 533.33333 / TILE_CELLS
SIDES = ((1, 0), (-1, 0), (0, 1), (0, -1))

SHALLOW = 0.3
LEAST_STEP = 1.5
LEVEL_WATER = 0.5
GAP_CELLS = 3
FALL_CELLS = 8
FALL_SPREAD = 1.5
LEAST_BODY = 24
LEAST_DROP = 0.3
END_SHARE = 0.03
CLOSE_ENOUGH = 1.0e-4
MOST_ROUNDS = 1500

THROUGHPUT = 0.75
SPEED_PER_SLOPE = 2.0
MOST_FROM_SLOPE = 0.12
MOST_SPEED = 0.24
LEAST_SPEED = 0.008
SPREAD_ROUNDS = 3

FLOW_MAGIC = b"VWR1"
FLOW_VERSION = 1
FLOW_HEADER = "<4s5I"
FLOW_TILE = "<3iI32s"
TILE_TEXELS = 256
BLOCK_SIDE = 16
BLOCKS = 16
BLOCK_BYTES = BLOCK_SIDE * BLOCK_SIDE * 2
STILL = 128
DECODE = 1.9921875 / 255.0
SPEED_SCALE = 0.70710677


def layer_cells(water, offset):
    liquid, _, low, high, left, top, width, height, shown, vertices = struct.unpack_from(WATER_LAYER, water, offset)
    corners = (width + 1) * (height + 1)
    levels = None
    if vertices and high - low > 0.01 and vertices + corners * 4 <= len(water):
        levels = struct.unpack_from("<%df" % corners, water, vertices)
        if not all(low - 1.0 <= level <= high + 1.0 for level in levels):
            levels = None
    for row in range(height):
        for column in range(width):
            place = row * width + column
            if shown and not water[shown + (place >> 3)] >> (place & 7) & 1:
                continue
            corner = row * (width + 1) + column
            level = (low + high) / 2.0
            if levels:
                below = corner + width + 1
                level = (levels[corner] + levels[corner + 1] + levels[below] + levels[below + 1]) / 4.0
            yield liquid, left + column, top + row, level


def water_cells(job):
    directory, tile = job
    if tile is None:
        return directory, [], []
    data = world.files.read("World\\Maps\\%s\\%s_%d_%d.adt" % (directory, directory, *tile))
    parts = list(world.chunks(data)) if data else []
    water = next((part for name, part in parts if name == b"MH2O"), None)
    if not water:
        return directory, [], []
    inland, sea = {}, []
    for index, land in enumerate(part for name, part in parts if name == b"MCNK"):
        layers, count, _ = struct.unpack_from(WATER_HEADER, water, index * struct.calcsize(WATER_HEADER))
        if not count:
            continue
        ground = dict(world.chunks(land[CHUNK_PARTS:])).get(b"MCVT")
        heights = struct.unpack_from("<145f", ground) if ground else (0.0,) * 145
        base = struct.unpack_from("<f", land, CHUNK_HEIGHT)[0]
        area = struct.unpack_from("<I", land, CHUNK_AREA)[0]
        across, down = tile[0] * TILE_CELLS + index % 16 * CELLS, tile[1] * TILE_CELLS + index // 16 * CELLS
        for layer in range(count):
            for liquid, column, row, level in layer_cells(water, layers + layer * WATER_LAYER_SIZE):
                if level < base + heights[row * GROUND_ROW + GROUND_INNER + column] - SHALLOW:
                    continue
                cell = across + column, down + row
                if liquid in SEA_LIQUIDS:
                    sea.append(cell)
                elif liquid in INLAND_LIQUIDS and (cell not in inland or level > inland[cell][0]):
                    inland[cell] = level, area
    return directory, list(inland.items()), sea


def bodies_of(levels):
    body, bodies = {}, []
    for start in levels:
        if start in body:
            continue
        members, waiting = [], deque([start])
        body[start] = len(bodies)
        while waiting:
            cell = waiting.popleft()
            members.append(cell)
            for right, down in SIDES:
                beside = cell[0] + right, cell[1] + down
                if beside in levels and beside not in body and abs(levels[beside] - levels[cell]) < LEAST_STEP:
                    body[beside] = len(bodies)
                    waiting.append(beside)
        bodies.append(members)
    return bodies, body


def ring_offsets(reach):
    offsets = [(right, down) for right in range(-reach, reach + 1) for down in range(-reach, reach + 1)]
    return sorted(((math.hypot(*offset), *offset) for offset in offsets if offset != (0, 0)
                   and math.hypot(*offset) <= reach))


def on_shore(cell, levels):
    return any((cell[0] + right, cell[1] + down) not in levels for right, down in SIDES)


def meetings(levels, body, sea):
    found = defaultdict(list)
    offsets = ring_offsets(FALL_CELLS)
    for cell, own in body.items():
        near_sea = False
        for distance, right, down in offsets if on_shore(cell, body) or fall_beside(cell, levels, body) else ():
            beside = cell[0] + right, cell[1] + down
            other = body.get(beside)
            if other is None:
                if beside in sea and not near_sea:
                    near_sea = True
                    found[own, "sea"].append((distance, cell, beside))
                continue
            if other != own:
                found[own, other].append((distance, cell, beside))
    return found


def fall_beside(cell, levels, body):
    return any(body.get((cell[0] + right, cell[1] + down), body[cell]) != body[cell] for right, down in SIDES)


def joined_bodies(bodies, found, levels):
    parent = list(range(len(bodies)))

    def root(index):
        while parent[index] != index:
            parent[index] = parent[parent[index]]
            index = parent[index]
        return index

    bridges = defaultdict(list)
    for (own, other), pairs in found.items():
        if other == "sea" or own > other:
            continue
        near = min(pairs)
        if near[0] > GAP_CELLS or abs(levels[near[1]] - levels[near[2]]) >= LEVEL_WATER:
            continue
        parent[root(own)] = root(other)
        bridges[own, other] = [pair[1:] for pair in sorted(pairs)[:4] if pair[0] <= near[0] + 1.0]
    return root, bridges


def falls_of(found, root, levels):
    outlets, inlets = defaultdict(set), defaultdict(set)
    for (own, other), pairs in found.items():
        near = min(pairs)
        reach = near[0] + FALL_SPREAD
        if other == "sea":
            outlets[root(own)].update(cell for distance, cell, _ in pairs if distance <= reach)
            continue
        if root(own) == root(other) or levels[near[1]] - levels[near[2]] < LEVEL_WATER:
            continue
        outlets[root(own)].update(cell for distance, cell, _ in pairs if distance <= reach)
        inlets[root(other)].update(beside for distance, _, beside in pairs if distance <= reach)
    return outlets, inlets


def farthest_from(starts, neighbours):
    distance = {cell: 0 for cell in starts}
    waiting = deque(starts)
    while waiting:
        cell = waiting.popleft()
        for beside in neighbours[cell]:
            if beside not in distance:
                distance[beside] = distance[cell] + 1
                waiting.append(beside)
    most = max(distance.values())
    return {cell for cell, steps in distance.items() if steps >= most * (1.0 - END_SHARE)} if most else set()


def ends_by_level(cells, levels):
    ordered = sorted(cells, key=levels.get)
    count = max(int(len(ordered) * END_SHARE), 3)
    return set(ordered[-count:]), set(ordered[:count])


def solved(index_of, neighbours, sources):
    around = [[index_of[beside] for beside in neighbours[cell]] for cell in index_of]
    count = len(around)
    potential, rest = [0.0] * count, list(sources)
    scaled = [value / max(len(beside), 1) for value, beside in zip(rest, around)]
    search = list(scaled)
    energy = sum(first * second for first, second in zip(rest, scaled))
    target = energy * CLOSE_ENOUGH * CLOSE_ENOUGH
    for _ in range(MOST_ROUNDS):
        if energy <= target or energy <= 0.0:
            break
        image = [len(beside) * search[index] - sum([search[other] for other in beside])
                 for index, beside in enumerate(around)]
        step = energy / sum([first * second for first, second in zip(search, image)])
        potential = [value + step * change for value, change in zip(potential, search)]
        rest = [value - step * change for value, change in zip(rest, image)]
        scaled = [value / max(len(beside), 1) for value, beside in zip(rest, around)]
        following = sum([first * second for first, second in zip(rest, scaled)])
        share = following / energy
        search = [value + share * change for value, change in zip(scaled, search)]
        energy = following
    return potential


def currents(potential, index_of):
    flow = {}
    for cell, index in index_of.items():
        parts = [0.0, 0.0]
        for right, down in SIDES:
            other = index_of.get((cell[0] + right, cell[1] + down))
            if other is not None:
                through = (potential[index] - potential[other]) / 2.0
                parts[0] += right * through
                parts[1] += down * through
        flow[cell] = tuple(parts)
    return flow


def drop_along(flow, levels):
    total = 0.0
    for (column, row), (right, down) in flow.items():
        here = levels[column, row]
        total += right * (here - levels.get((column + 1, row), here))
        total += down * (here - levels.get((column, row + 1), here))
    return total


def slope_at(cell, levels):
    across = [levels[beside] for beside in ((cell[0] - 2, cell[1]), cell, (cell[0] + 2, cell[1])) if beside in levels]
    along = [levels[beside] for beside in ((cell[0], cell[1] - 2), cell, (cell[0], cell[1] + 2)) if beside in levels]
    rise = [(max(line) - min(line)) / (max(len(line) - 1, 1) * 2.0 * CELL_YARDS) for line in (across, along)]
    return math.hypot(*rise)


def flow_of_river(job):
    levels, bridges, outlets, inlets = job
    neighbours = {cell: [(cell[0] + right, cell[1] + down) for right, down in SIDES
                         if (cell[0] + right, cell[1] + down) in levels] for cell in levels}
    for first, second in bridges:
        neighbours[first].append(second)
        neighbours[second].append(first)
    drops = max(levels.values()) - min(levels.values()) >= LEAST_DROP
    if outlets and not inlets:
        inlets = farthest_from(outlets, neighbours)
    elif inlets and not outlets:
        outlets = set(levels)
    elif not inlets:
        if not drops:
            return "still", {}
        inlets, outlets = ends_by_level(levels, levels)
    index_of = {cell: index for index, cell in enumerate(levels)}
    for attempt in range(2):
        sources = [0.0] * len(index_of)
        for cells, sign in ((inlets, 1.0), (outlets, -1.0)):
            for cell in cells:
                sources[index_of[cell]] += sign / max(len(cells), 1)
        if not inlets or not outlets:
            return "still", {}
        flow = currents(solved(index_of, neighbours, sources), index_of)
        if attempt or not drops or drop_along(flow, levels) >= 0.0:
            break
        inlets, outlets = ends_by_level(levels, levels)
    moving = {}
    for cell, (right, down) in flow.items():
        strength = math.hypot(right, down)
        if strength <= 0.0:
            continue
        carried = min(strength * THROUGHPUT / 0.02, 1.0)
        speed = strength * THROUGHPUT + carried * min(slope_at(cell, levels) * SPEED_PER_SLOPE, MOST_FROM_SLOPE)
        speed = MOST_SPEED * math.tanh(speed / MOST_SPEED)
        moving[cell] = right / strength * speed, down / strength * speed
    return "turned" if attempt else "flowing", moving


def softened(flow, levels):
    smooth = {}
    for cell in levels:
        near = [(flow.get((cell[0] + right, cell[1] + down), (0.0, 0.0)), 1.0 if right or down else 4.0)
                for right in (-1, 0, 1) for down in (-1, 0, 1) if (cell[0] + right, cell[1] + down) in levels]
        weight = sum(share for _, share in near)
        smooth[cell] = tuple(sum(value[axis] * share for value, share in near) / weight for axis in (0, 1))
    return smooth


def past_the_banks(flow):
    grown = dict(flow)
    for _ in range(SPREAD_ROUNDS):
        added = defaultdict(list)
        for (column, row), value in grown.items():
            for right, down in SIDES:
                beside = column + right, row + down
                if beside not in grown:
                    added[beside].append(value)
        for cell, values in added.items():
            grown[cell] = tuple(sum(value[axis] for value in values) / len(values) for axis in (0, 1))
    return grown


def encoded(value):
    return min(max(int(round((value + 1.0) / DECODE)), 0), 255)


def tile_blocks(tile, flow):
    left, top = tile[0] * TILE_CELLS, tile[1] * TILE_CELLS
    still = 0.0, 0.0
    blocks = {}
    wanted = {((column - left) // CELLS, (row - top) // CELLS) for column, row in flow
              if left <= column < left + TILE_CELLS and top <= row < top + TILE_CELLS}
    for across, down in wanted:
        texels = bytearray()
        fastest = 0.0
        for y in range(down * BLOCK_SIDE, (down + 1) * BLOCK_SIDE):
            row = y / (TILE_TEXELS - 1) * TILE_CELLS - 0.5 + top
            lower = math.floor(row)
            for x in range(across * BLOCK_SIDE, (across + 1) * BLOCK_SIDE):
                column = x / (TILE_TEXELS - 1) * TILE_CELLS - 0.5 + left
                first = math.floor(column)
                a, b = column - first, row - lower
                corners = ((flow.get((first, lower), still), (1 - a) * (1 - b)),
                           (flow.get((first + 1, lower), still), a * (1 - b)),
                           (flow.get((first, lower + 1), still), (1 - a) * b),
                           (flow.get((first + 1, lower + 1), still), a * b))
                right = sum(value[0] * share for value, share in corners) / SPEED_SCALE
                south = sum(value[1] * share for value, share in corners) / SPEED_SCALE
                fastest = max(fastest, math.hypot(right, south) * SPEED_SCALE)
                texels += bytes((encoded(-right), encoded(south)))
        if fastest >= LEAST_SPEED:
            blocks[down * BLOCKS + across] = bytes(texels)
    return tile, blocks


def tile_job(job):
    return tile_blocks(*job)


def read_flow(path):
    data = path.read_bytes()
    magic, version, size, tiles, _, side = struct.unpack_from(FLOW_HEADER, data)
    if magic != FLOW_MAGIC or version != FLOW_VERSION or size != len(data) or side != BLOCK_SIDE:
        raise SystemExit("%s is not a water flow file" % path)
    start = struct.calcsize(FLOW_HEADER)
    texels = start + tiles * struct.calcsize(FLOW_TILE)
    found = {}
    for index in range(tiles):
        map_id, x, y, first, mask = struct.unpack_from(FLOW_TILE, data, start + index * struct.calcsize(FLOW_TILE))
        moving = [block for block in range(BLOCKS * BLOCKS) if mask[block // 8] >> (block % 8) & 1]
        found[map_id, x, y] = {block: data[texels + (first + order) * BLOCK_BYTES:][:BLOCK_BYTES]
                               for order, block in enumerate(moving)}
    return found


def write_flow(path, tiles):
    records, texels, first = [], [], 0
    for (map_id, x, y), blocks in sorted(tiles.items()):
        mask = bytearray(BLOCKS * BLOCKS // 8)
        for block in sorted(blocks):
            mask[block // 8] |= 1 << (block % 8)
            texels.append(blocks[block])
        records.append(struct.pack(FLOW_TILE, map_id, x, y, first, bytes(mask)))
        first += len(blocks)
    body = b"".join(records) + b"".join(texels)
    size = struct.calcsize(FLOW_HEADER) + len(body)
    path.write_bytes(struct.pack(FLOW_HEADER, FLOW_MAGIC, FLOW_VERSION, size, len(records), first, BLOCK_SIDE) + body)


def rivers_of(levels, sea):
    bodies, body = bodies_of(levels)
    found = meetings(levels, body, sea)
    root, bridges = joined_bodies(bodies, found, levels)
    outlets, inlets = falls_of(found, root, levels)
    members, links = defaultdict(dict), defaultdict(list)
    for index, cells in enumerate(bodies):
        members[root(index)].update((cell, levels[cell]) for cell in cells)
    for (own, _), pairs in bridges.items():
        links[root(own)] += pairs
    return [(cells, links[index], outlets[index], inlets[index]) for index, cells in members.items()
            if len(cells) >= LEAST_BODY]


def main():
    parser = argparse.ArgumentParser(description=DESCRIPTION)
    parser.add_argument("client", type=Path, help="the Data folder of the 5.4.8 client")
    parser.add_argument("source", type=Path, help="waterflow.bin of the old world")
    parser.add_argument("target", type=Path)
    parser.add_argument("--jobs", type=int, default=14)
    arguments = parser.parse_args()

    tiles = read_flow(arguments.source)
    parents, _ = areas(world.locale_files(arguments.client))
    world.files = world.client_files(arguments.client)
    numbers = {**OLD_MAPS, **NEW_MAPS}
    inland, seas = defaultdict(dict), defaultdict(set)
    jobs = [job for directory in numbers for job in world.jobs_for(directory)]
    with ProcessPoolExecutor(arguments.jobs, initializer=world.start_worker, initargs=(world.files, None)) as pool:
        for directory, cells, sea in pool.map(water_cells, jobs, chunksize=8):
            seas[directory].update(sea if cells else ())
            inland[directory].update((cell, level) for cell, (level, area) in cells if directory in NEW_MAPS
                                     or zone_of(area, parents) in NEW_ZONES_ON_OLD_MAPS)
        rivers = [(directory, river) for directory in numbers
                  for river in rivers_of(inland[directory], seas[directory])]
        rivers.sort(key=lambda entry: -len(entry[1][0]))
        flows, tally = defaultdict(dict), Counter()
        for (directory, river), (kind, flow) in zip(rivers, pool.map(flow_of_river, [river for _, river in rivers])):
            tally[directory, kind] += 1
            if flow:
                flows[directory].update(past_the_banks(softened(flow, river[0])))
        added = Counter()
        for directory, flow in flows.items():
            by_tile = defaultdict(dict)
            for (column, row), value in flow.items():
                for x in {(column - 1) // TILE_CELLS, (column + 1) // TILE_CELLS}:
                    for y in {(row - 1) // TILE_CELLS, (row + 1) // TILE_CELLS}:
                        by_tile[x, y][column, row] = value
            for (x, y), blocks in pool.map(tile_job, by_tile.items()):
                held = tiles.setdefault((numbers[directory], x, y), {})
                new = {block: texels for block, texels in blocks.items() if block not in held}
                held.update(new)
                added[directory] += len(new)
    tiles = {place: blocks for place, blocks in tiles.items() if blocks}
    write_flow(arguments.target, tiles)
    for directory in numbers:
        kinds = {kind: count for (where, kind), count in sorted(tally.items()) if where == directory}
        print("%-20s %4d blocks added, bodies of water %s" % (directory, added[directory], kinds))
    print("%d tiles, %d bytes" % (len(tiles), arguments.target.stat().st_size))


if __name__ == "__main__":
    main()
