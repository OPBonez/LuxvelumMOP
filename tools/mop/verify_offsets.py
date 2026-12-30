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

GUARDS = [
    ("ILoadD3dLib prologue", LOAD_D3D_LIB_RVA, bytes.fromhex("4883EC28")),
    ("ILoadD3dLib reads the reference count", LOAD_D3D_LIB_RVA + 4, bytes.fromhex("8B05")),
    ("IUnloadD3dLib prologue", UNLOAD_D3D_LIB_RVA, bytes.fromhex("4883EC28")),
    ("IUnloadD3dLib decrements the reference count", UNLOAD_D3D_LIB_RVA + 4, bytes.fromhex("FF0D")),
    ("device creation calls through the pointer", 0x0011EEC3, bytes.fromhex("FF15")),
]

RIP_TARGETS = [
    ("ILoadD3dLib reference count", LOAD_D3D_LIB_RVA + 4, 6, REFERENCE_COUNT_RVA),
    ("IUnloadD3dLib reference count", UNLOAD_D3D_LIB_RVA + 4, 6, REFERENCE_COUNT_RVA),
    ("device creation pointer", 0x0011EEC3, 6, CREATE_DEVICE_POINTER_RVA),
    ("the server clock is written", 0x0038578C, 7, GAME_MINUTE_RVA),
    ("the map id is written", 0x007C06EC, 6, MAP_ID_RVA),
    ("the zone id is written", 0x007CCF5A, 6, ZONE_ID_RVA),
    ("the area id is written", 0x007CCF60, 6, AREA_ID_RVA),
    ("the zone id is returned", 0x007CCF0F, 6, ZONE_ID_RVA),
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
