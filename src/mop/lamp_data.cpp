#include "lamp_data.h"

#include "../log.h"

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace mop
{
namespace
{
constexpr char kFileMagic[4] = {'L', 'M', 'P', '1'};
constexpr uint32_t kMostMaps = 4096;
constexpr uint64_t kMostPlacedLamps = 1000000;

struct Header
{
    char magic[4];
    uint32_t mapCount;
};

struct MapEntry
{
    uint32_t mapId;
    uint32_t lampCount;
};

struct FileCloser
{
    void operator()(std::FILE* file) const { std::fclose(file); }
};

std::vector<MapEntry> g_maps;
std::vector<PlacedLamp> g_lamps;

template <typename T>
bool ReadAll(std::FILE* file, std::vector<T>& values, size_t count)
{
    values.resize(count);
    return std::fread(values.data(), sizeof(T), count, file) == count;
}

bool ReadLamps(std::FILE* file)
{
    Header header = {};
    if (std::fread(&header, sizeof(header), 1, file) != 1 ||
        std::memcmp(header.magic, kFileMagic, sizeof(kFileMagic)) != 0 || header.mapCount > kMostMaps ||
        !ReadAll(file, g_maps, header.mapCount))
    {
        return false;
    }
    uint64_t lamps = 0;
    for (const MapEntry& map : g_maps)
    {
        lamps += map.lampCount;
    }
    return lamps <= kMostPlacedLamps && ReadAll(file, g_lamps, static_cast<size_t>(lamps)) &&
           std::fgetc(file) == EOF;
}
}

bool LoadLampData(const std::string& path)
{
    const std::unique_ptr<std::FILE, FileCloser> file(std::fopen(path.c_str(), "rb"));
    if (!file)
    {
        VF_LOG_INFO("mop: no placed lamps, %s is missing", path.c_str());
        return false;
    }
    if (!ReadLamps(file.get()))
    {
        g_maps.clear();
        g_lamps.clear();
        VF_LOG_ERROR("mop: no placed lamps, %s is damaged", path.c_str());
        return false;
    }
    VF_LOG_INFO("mop: %zu placed lamps on %zu maps from %s", g_lamps.size(), g_maps.size(), path.c_str());
    return true;
}

PlacedLamps LampsOfMap(int mapId)
{
    size_t first = 0;
    for (const MapEntry& map : g_maps)
    {
        if (map.mapId == static_cast<uint32_t>(mapId))
        {
            return {g_lamps.data() + first, map.lampCount};
        }
        first += map.lampCount;
    }
    return {};
}
}
