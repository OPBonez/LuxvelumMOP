import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from client_image import ClientImage

EXPECTED_TIMESTAMP = 0x539B64F3
EXPECTED_IMAGE_BASE = 0x140000000

LOAD_D3D_LIB_RVA = 0x0011D6F0
UNLOAD_D3D_LIB_RVA = 0x0011BCB0
CREATE_DEVICE_RVA = 0x0011EDBD

REFERENCE_COUNT_RVA = 0x0129F600
D3D11_MODULE_RVA = 0x0129F608
DXGI_MODULE_RVA = 0x0129F610
CREATE_DEVICE_POINTER_RVA = 0x0129F618
CREATE_FACTORY_POINTER_RVA = 0x0129F620

GAME_MINUTE_RVA = 0x0135F010
ZONE_ID_RVA = 0x014A214C
AREA_ID_RVA = 0x014A2150
MAP_ID_RVA = 0x014A21E0
SKY_RVA = 0x0164C0D8
IN_WORLD_RVA = 0x014A2076
WORLD_RVA = 0x01573150
OWN_CHARACTER_RVA = 0x0157C3C0
DEATH_EFFECT_RVA = 0x014A13A8
GLOW_EFFECT_RVA = 0x014A13A0
SCREEN_EFFECTS_RVA = 0x0164E3F0
SUN_SHOWS_RVA = 0x00EB8D08
SUN_HIDES_RVA = 0x01046A40
STORM_SCALE_RVA = 0x00E9F0F4
INDOOR_SCALE_RVA = 0x00EAD524
MOST_STORM_RVA = 0x00E92B14
OPEN_ARCHIVE_RVA = 0x0001C3F0
ARCHIVE_FLAGS_RVA = 0x0118100C
ARCHIVE_COUNT_RVA = 0x01273528
LIGHT_TABLE_ROWS_RVA = 0x0135E798
GRAPHICS_DEVICE_RVA = 0x01298218
WATER_FOG_SHADER_RVA = 0x0136A9F0
WATER_BELOW_SHADER_RVA = 0x0136A9F8
WATER_ABOVE_SHADER_RVA = 0x0136AA00
WATER_VERTEX_SHADER_RVA = 0x0136AA08
GRASS_SHADER_RVA = 0x0157D4F8
GRASS_DEPTH_SHADER_RVA = 0x0157D508
SHADER_CONSTANTS_RVA = 0x0157D5B0
RIPPLE_SPREAD_SHADER_RVA = 0x013695A0
RIPPLE_DISC_SHADER_RVA = 0x013695B0
RIPPLE_WINDOW_COUNT_RVA = 0x0136953C
SHADER_TABLES_RVA = 0x0129F350
STAGE_CONSTANTS_RVA = 0x01298230
DRAW_MODELS_RVA = 0x0017E0B0

GUARDS = [
    ("ILoadD3dLib prologue", LOAD_D3D_LIB_RVA, bytes.fromhex("4883EC28")),
    ("ILoadD3dLib reads the reference count", LOAD_D3D_LIB_RVA + 4, bytes.fromhex("8B05")),
    ("IUnloadD3dLib prologue", UNLOAD_D3D_LIB_RVA, bytes.fromhex("4883EC28")),
    ("IUnloadD3dLib decrements the reference count", UNLOAD_D3D_LIB_RVA + 4, bytes.fromhex("FF0D")),
    ("device creation calls through the pointer", 0x0011EEC3, bytes.fromhex("FF15")),
    ("the sky is reached through its holder", 0x00CA8200, bytes.fromhex("488B09")),
    ("the storm is stored at 0x58", 0x00CAC040, bytes.fromhex("F30F114958")),
    ("the time of day is read at 0x10", 0x00CAD0CB, bytes.fromhex("F30F105110")),
    ("the sky centre is read at 0x18", 0x00CAD236, bytes.fromhex("F30F104318")),
    ("the sun is stored at 0x6B8", 0x00CAD21E, bytes.fromhex("F30F11B3B8060000")),
    ("the moon is stored at 0x6E0", 0x00CAD3D5, bytes.fromhex("F30F11B3E0060000")),
    ("the hour the sun shows", SUN_SHOWS_RVA, bytes.fromhex("398E633E")),
    ("the hour the sun hides", SUN_HIDES_RVA, bytes.fromhex("1DC7513F")),
    ("the storm is read back at 0x58", 0x00CAF09A, bytes.fromhex("F30F104358")),
    ("the storm is scaled by 4", STORM_SCALE_RVA, bytes.fromhex("00008040")),
    ("the storm stops at a quarter", MOST_STORM_RVA, bytes.fromhex("0000803E")),
    ("the blended light is kept at 0x1B0", 0x00CAE2AC, bytes.fromhex("4C8DAFB0010000")),
    ("the direct light is read from the light data", 0x00CB1E30, bytes.fromhex("458B420C")),
    ("the direct light is the blend's second colour", 0x00CB1EE8, bytes.fromhex("44894304")),
    ("the ambient light is read from the light data", 0x00CB1EEC, bytes.fromhex("458B4210")),
    ("the ambient light is the blend's first colour", 0x00CB1FAB, bytes.fromhex("448903")),
    ("the sun's colour is read from the light data", 0x00CB24D9, bytes.fromhex("458B422C")),
    ("the sun's colour is the blend's tenth colour", 0x00CB258C, bytes.fromhex("44894324")),
    ("the camera position is handed to the sky", 0x009D0DF5, bytes.fromhex("4881C2901A0000")),
    ("the look direction is handed to the sky", 0x009D0DDD, bytes.fromhex("4C8D82A81A0000")),
    ("the look direction is kept at 0x30", 0x00CABF94, bytes.fromhex("894130")),
    ("the look direction starts from the point looked at", 0x009E0E72, bytes.fromhex("F3410F5C0424")),
    ("the camera's liquid is found by its level", 0x009DAD3B, bytes.fromhex("F30F5CCA")),
    ("the depth below the level is kept", 0x009DAD3F, bytes.fromhex("F30F118B601C0000")),
    ("the liquid's type is kept", 0x009DADF5, bytes.fromhex("89BB5C1C0000")),
    ("the liquid's type is kept in the sky at 0x3C", 0x00CAC033, bytes.fromhex("89413C")),
    ("the depth is kept in the sky at 0x40", 0x00CAC029, bytes.fromhex("F30F114140")),
    ("the building and its fog are handed to the sky at 0x174", 0x00CAEF90, bytes.fromhex("889174010000")),
    ("the room is handed to the sky at 0x1A8", 0x00CAF00D, bytes.fromhex("448889A8010000")),
    ("the first sky colour is kept at 0xC of the blended light", 0x00CB2067, bytes.fromhex("4489430C458B4218")),
    ("the last sky colour is kept at 0x1C", 0x00CB2355, bytes.fromhex("4489431C458B4228")),
    ("the near sea colour is kept at 0x38", 0x00CB2943, bytes.fromhex("44894338458B4244")),
    ("the far sea colour is kept at 0x3C", 0x00CB2A00, bytes.fromhex("4489433C458B4248")),
    ("the near river colour is kept at 0x40", 0x00CB2ABA, bytes.fromhex("44894340458B424C")),
    ("the far river colour is kept at 0x44", 0x00CB2B7C, bytes.fromhex("44894344")),
    ("the indoor blend is kept at 0xE4", 0x00CAC568, bytes.fromhex("F30F119BE4000000")),
    ("the indoor blend asks for a building", 0x00CAC561, bytes.fromhex("80BB7401000000")),
    ("the indoor blend asks for a room", 0x00CAC576, bytes.fromhex("80BBA801000000")),
    ("the indoor blend is full 25 yards inside", INDOOR_SCALE_RVA, bytes.fromhex("0AD7233D")),
    ("rooms open to the sky do not count", 0x009E3E32, bytes.fromhex("F6407848")),
    ("the world's model scene is returned from 0x30", 0x009B888C, bytes.fromhex("488B4030")),
    ("the own character's position is asked of its object", 0x007B1B61, bytes.fromhex("FF9038010000")),
    ("that position is the world's eighth argument", 0x007B1C8F, bytes.fromhex("48894C2438")),
    ("the eighth argument is taken", 0x009BB867, bytes.fromhex("488B8C24B8000000")),
    ("the death effect is the screen's second", 0x007B1056, bytes.fromhex("B901000000")),
    ("the blur under water is 0x54", 0x007B1769, bytes.fromhex("40B654")),
    ("an effect without passes is left alone", 0x00D04380, bytes.fromhex("83791000")),
    ("the glow's waving pass hangs at 0x30", 0x00D04396, bytes.fromhex("488B5130")),
    ("the waving pass keeps its colour at 8", 0x00D043BC, bytes.fromhex("894208")),
    ("an effect's passes hang at 0x18", 0x00D043BF, bytes.fromhex("488B4118")),
    ("the glow's last pass is the third", 0x00D043C8, bytes.fromhex("488B4810")),
    ("the last pass keeps its colour at 8", 0x00D043D5, bytes.fromhex("894108")),
    ("the last pass reads its colour as it draws", 0x00D0770A, bytes.fromhex("498D5508")),
    ("a light's scene is its first field", 0x00171C33, bytes.fromhex("488B09")),
    ("a point light has type 1 at 0xC", 0x00171C3F, bytes.fromhex("837B0C01")),
    ("a light is on at 0x64", 0x00171C26, bytes.fromhex("83796400")),
    ("the light table hangs at 0x80", 0x00171D13, bytes.fromhex("488B8880000000")),
    ("the light table is 0x2000 bytes", 0x00171C63, bytes.fromhex("B900200000")),
    ("a light's position is read at 0x10", 0x00171E58, bytes.fromhex("418B4010")),
    ("a light's colour is read at 0x40", 0x00171E6F, bytes.fromhex("418B4040")),
    ("a light's falloff is read at 0x58", 0x00171E8B, bytes.fromhex("418B4058")),
    ("the link before a light is kept at 0x68", 0x00171D22, bytes.fromhex("4C894368")),
    ("the next light is kept at 0x70", 0x00171D1E, bytes.fromhex("488D4B70")),
    ("an archive is opened", OPEN_ARCHIVE_RVA, bytes.fromhex("48895C240848896C2410565741544881EC30040000")),
    ("the graphics states hang at 0x27F8", 0x00133C84, bytes.fromhex("4C8B91F8270000")),
    ("a graphics state is three words", 0x00133C8E, bytes.fromhex("4C8D0C40")),
    ("the pixel shader is the last state, 0x51", 0x00133C92, bytes.fromhex("83FA51")),
    ("the pixel shader is set from its first field", 0x00130DB3, bytes.fromhex("488B13")),
    ("the pixel shader is set through slot 9", 0x00130DBF, bytes.fromhex("FF5048")),
    ("the vertex shader is set from its first field", 0x00130AE3, bytes.fromhex("488B13")),
    ("the vertex shader is set through slot 11", 0x00130AEF, bytes.fromhex("FF5058")),
    ("the grass draws set state 0x4D", 0x009F4B9D, bytes.fromhex("BA4D000000")),
    ("the grass depth draws set state 0x4D", 0x009F49DC, bytes.fromhex("BA4D000000")),
    ("instancing is the lowest bit of the grass variant", 0x009F4B99, bytes.fromhex("448D0456")),
    ("lamps and shadows are its highest bits", 0x009F4B87, bytes.fromhex("438D4C7500")),
    ("the variants are counted at 0x58", 0x001187D9, bytes.fromhex("3B7B58")),
    ("a shader is 0x38 bytes", 0x001187C9, bytes.fromhex("486BD238")),
    ("the variants hang at 0x60", 0x001187CD, bytes.fromhex("48035360")),
    ("the picture of a ripple window is kept at 0x13694B8", 0x0056B29F, bytes.fromhex("418984BEB8943601")),
    ("the corner of a ripple window is kept at 0x1369648", 0x0056B30A, bytes.fromhex("4189848E48963601")),
    ("its size in yards is read at 0x1369660", 0x0056B300, bytes.fromhex("F3410F5E94FE60963601")),
    ("its size in points is set at 0x13694C8", 0x0056BF0E, bytes.fromhex("C705B0D5DF0000040000")),
    ("a ripple step's length is read at 0x13694C0", 0x0056B820, bytes.fromhex("478B8C3DC0943601")),
    ("the share of a ripple step passed is kept at 0x13694D0", 0x0056B858, bytes.fromhex("F3430F118C3DD0943601")),
    ("the last ripple step is kept at 0x13694D8", 0x0056B871, bytes.fromhex("4389B43DD8943601")),
    ("passing discs are listed at 0x13696D0", 0x0056B7BE, bytes.fromhex("4A8D8C3BD0963601")),
    ("the passing discs are cleared", 0x00569B90, bytes.fromhex("4689B42BD0963601")),
    ("the units' discs are listed at 0x1369710", 0x0056B8A0, bytes.fromhex("4A8DAC3810973601")),
    ("the entries of a list of discs hang at 8", 0x0056A1C0, bytes.fromhex("498B4608")),
    ("a disc's strength is read at 0x10", 0x0056A1C8, bytes.fromhex("F3440F104210")),
    ("a disc's radius is read at 0xC", 0x0056A1E2, bytes.fromhex("F30F10420C")),
    ("a disc's second number is read at 4", 0x0056A2AA, bytes.fromhex("F30F104A04")),
    ("a table of shaders is empty at 0x48", 0x001FAA38, bytes.fromhex("837948FF")),
    ("its buckets hang at 0x30", 0x001FAA50, bytes.fromhex("4D8B6D30")),
    ("a bucket is 0x18 bytes and starts at 0x10", 0x001FAA5C, bytes.fromhex("4F8D24494B8B5CE510")),
    ("the next shader is kept at 8 past the link", 0x001FAA80, bytes.fromhex("488B7C1808")),
    ("a shader's name hangs at 0x28", 0x001FAA89, bytes.fromhex("488B4B28")),
    ("a table of shaders is 0x50 bytes", 0x001194DB, bytes.fromhex("4B8D34A4")),
    ("a shader's constant bytes are kept at 0x1C", 0x00130ED2, bytes.fromhex("410FB7581C")),
    ("a stage's constants end 0x1008 before its count", 0x00130F94, bytes.fromhex("488D97F8EFFFFF")),
    ("the next stage's constants follow at 0x1010", 0x00130FEC, bytes.fromhex("4881C710100000")),
    ("the see-through world keeps 0x68 bytes of the stack", 0x00A0CB70, bytes.fromhex("40564883EC60")),
    ("the order of drawing asks for the camera's liquid", 0x00A0CC49, bytes.fromhex("83BB5C1C000000")),
    ("the glow is returned from 0x208", 0x00CA8863, bytes.fromhex("F30F108008020000")),
]

RIP_TARGETS = [
    ("ILoadD3dLib reference count", LOAD_D3D_LIB_RVA + 4, 6, REFERENCE_COUNT_RVA),
    ("IUnloadD3dLib reference count", UNLOAD_D3D_LIB_RVA + 4, 6, REFERENCE_COUNT_RVA),
    ("device creation pointer", 0x0011EEC3, 6, CREATE_DEVICE_POINTER_RVA),
    ("the server clock is written", 0x0038578C, 7, GAME_MINUTE_RVA),
    ("the map id is written", 0x007C06EC, 6, MAP_ID_RVA),
    ("the in-world flag is read", 0x007BE054, 7, IN_WORLD_RVA),
    ("the zone id is written", 0x007CCF5A, 6, ZONE_ID_RVA),
    ("the area id is written", 0x007CCF60, 6, AREA_ID_RVA),
    ("the zone id is returned", 0x007CCF0F, 6, ZONE_ID_RVA),
    ("the world is read for its model scene", 0x009B8880, 7, WORLD_RVA),
    ("the own character's position is kept, first number", 0x009BB89E, 6, OWN_CHARACTER_RVA),
    ("the own character's position is kept, second number", 0x009BB8A7, 6, OWN_CHARACTER_RVA + 4),
    ("the own character's position is kept, third number", 0x009BB8B8, 6, OWN_CHARACTER_RVA + 8),
    ("the death effect is kept", 0x007B5ED9, 7, DEATH_EFFECT_RVA),
    ("the glow effect is kept", 0x007B5EA3, 7, GLOW_EFFECT_RVA),
    ("the glow effect is handed the blur", 0x007B179A, 7, GLOW_EFFECT_RVA),
    ("the death effect is taken for the screen", 0x007B104F, 7, DEATH_EFFECT_RVA),
    ("the screen's effects are set", 0x00D01D19, 7, SCREEN_EFFECTS_RVA),
    ("the sky holder is returned", 0x00CA81F0, 7, SKY_RVA),
    ("the sky holder is cleared", 0x00CA93DE, 7, SKY_RVA),
    ("the storm scale is applied", 0x00CAF0A7, 8, STORM_SCALE_RVA),
    ("the indoor scale is applied", 0x00CAC544, 8, INDOOR_SCALE_RVA),
    ("the archive flags are read", 0x00005568, 7, ARCHIVE_FLAGS_RVA),
    ("an update archive is opened", 0x00005148, 5, OPEN_ARCHIVE_RVA),
    ("the archive count is kept", 0x000099E5, 6, ARCHIVE_COUNT_RVA),
    ("the light table's rows are counted", 0x00CB1C15, 6, LIGHT_TABLE_ROWS_RVA),
    ("the graphics device is read for the water", 0x00574728, 7, GRAPHICS_DEVICE_RVA),
    ("the water's vertex shader is kept", 0x0057475C, 7, WATER_VERTEX_SHADER_RVA),
    ("the shader for water from above is kept", 0x0057477B, 7, WATER_ABOVE_SHADER_RVA),
    ("the shader for water from below is kept", 0x0057479A, 7, WATER_BELOW_SHADER_RVA),
    ("the shader for water in the fog is kept", 0x005747A6, 7, WATER_FOG_SHADER_RVA),
    ("the grass shader is kept", 0x009F483C, 7, GRASS_SHADER_RVA),
    ("the grass depth shader is kept", 0x009F4801, 7, GRASS_DEPTH_SHADER_RVA),
    ("the grass shader is read for a draw", 0x009F4B92, 7, GRASS_SHADER_RVA),
    ("the grass depth shader is read for a draw", 0x009F49D3, 7, GRASS_DEPTH_SHADER_RVA),
    ("a place of the grass is constant 23", 0x009F5E12, 8, SHADER_CONSTANTS_RVA + 23 * 16),
    ("the grass's own wind is constant 24", 0x009F2BC1, 7, SHADER_CONSTANTS_RVA + 24 * 16),
    ("the shader that spreads ripples is read for a draw", 0x0056B544, 7, RIPPLE_SPREAD_SHADER_RVA),
    ("the shader for discs of ripples is read for a draw", 0x0056A6B6, 7, RIPPLE_DISC_SHADER_RVA),
    ("the ripple windows are counted", 0x0056B79D, 7, RIPPLE_WINDOW_COUNT_RVA),
    ("the tables of shaders", 0x001194D1, 7, SHADER_TABLES_RVA),
    ("the constants of the vertex shader", 0x00130E93, 7, STAGE_CONSTANTS_RVA + 0x1008),
    ("the solid world is drawn", 0x00A0D2FC, 5, 0x00A0CFE0),
    ("the see-through world is drawn", 0x00A0D304, 5, 0x00A0CB70),
    ("the models on the camera's side of the water are drawn", 0x00A0CD77, 5, DRAW_MODELS_RVA),
    ("the last models are drawn", 0x00A0CD85, 5, DRAW_MODELS_RVA),
    ("what follows the last models is drawn", 0x00A0CD97, 5, 0x00A04D60),
    ("what follows the world is drawn", 0x00A0D30D, 5, 0x009DCEE0),
    ("the storm limit is applied", 0x009C0716, 8, MOST_STORM_RVA),
]

STRING_ANCHORS = [
    (LOAD_D3D_LIB_RVA, "d3d11.dll"),
    (LOAD_D3D_LIB_RVA, "dxgi.dll"),
    (LOAD_D3D_LIB_RVA, "D3D11CreateDevice"),
    (LOAD_D3D_LIB_RVA, "CreateDXGIFactory1"),
]


def rip_target(image, rva, length):
    data = image.read(image.image_base + rva, length)
    if data is None or len(data) < length:
        return None
    displacement = int.from_bytes(data[length - 4 :], "little", signed=True)
    return rva + length + displacement


def check(image):
    failures = []

    if image.timestamp != EXPECTED_TIMESTAMP:
        failures.append("timestamp is 0x%08X, expected 0x%08X" % (image.timestamp, EXPECTED_TIMESTAMP))
    if image.image_base != EXPECTED_IMAGE_BASE:
        failures.append("image base is 0x%X, expected 0x%X" % (image.image_base, EXPECTED_IMAGE_BASE))
    if not image.is_64bit:
        failures.append("image is not 64-bit")

    for name, rva, expected in GUARDS:
        found = image.read(image.image_base + rva, len(expected))
        if found != expected:
            failures.append("%s at RVA 0x%X: found %s, expected %s"
                            % (name, rva, found.hex() if found else "nothing", expected.hex()))

    for name, rva, length, expected_rva in RIP_TARGETS:
        found = rip_target(image, rva, length)
        if found != expected_rva:
            failures.append("%s at RVA 0x%X resolves to 0x%X, expected 0x%X"
                            % (name, rva, found or 0, expected_rva))

    function = image.read(image.image_base + LOAD_D3D_LIB_RVA, 0xF8)
    for _, text in STRING_ANCHORS:
        matches = [va for va, found in image.strings() if found == text]
        reachable = False
        for va in matches:
            for offset in range(0, len(function) - 6):
                site = image.image_base + LOAD_D3D_LIB_RVA + offset
                displacement = int.from_bytes(function[offset + 3 : offset + 7], "little", signed=True)
                if function[offset] in (0x48, 0x4C) and function[offset + 1] == 0x8D:
                    if site + 7 + displacement == va:
                        reachable = True
        if not reachable:
            failures.append("ILoadD3dLib does not reference %r" % text)

    return failures


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("client", type=Path)
    arguments = parser.parse_args(argv)

    image = ClientImage(arguments.client)
    failures = check(image)

    print("client   %s" % arguments.client)
    print("machine  %s" % ("x64" if image.is_64bit else "x86"))
    print("stamp    0x%08X" % image.timestamp)
    if failures:
        print("FAILED   %d guard(s)" % len(failures))
        for failure in failures:
            print("   - %s" % failure)
        return 1
    print("PASSED   %d byte guards, %d RIP targets, %d string anchors"
          % (len(GUARDS), len(RIP_TARGETS), len(STRING_ANCHORS)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
