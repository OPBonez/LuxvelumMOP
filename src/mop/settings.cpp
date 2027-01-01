#include "settings.h"

#include "../log.h"
#include "../world_image.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mop
{
namespace
{
constexpr const char* kSection = "Luxvelum";
constexpr float kMostRegionLamps = 16.0f;

Settings g_now;
std::string g_iniPath;

constexpr Setting OnlyInIni(const char* key, bool& on)
{
    return {key, SettingGroup::IniOnly, key, "", &on, nullptr, 0.0f, 1.0f, "", false};
}

constexpr Setting OnlyInIni(const char* key, float& value)
{
    return {key, SettingGroup::IniOnly, key, "", nullptr, &value, 0.0f, 0.0f, "", false};
}

constexpr Setting Switch(SettingGroup group, const char* key, const char* label, bool& on, const char* help)
{
    return {key, group, label, help, &on, nullptr, 0.0f, 1.0f, "", false};
}

constexpr Setting Range(SettingGroup group, const char* key, const char* label, float& value, float least, float most,
                        const char* help, const char* format = "%.2f")
{
    return {key, group, label, help, nullptr, &value, least, most, format, false};
}

constexpr Setting FineRange(SettingGroup group, const char* key, const char* label, float& value, float least,
                            float most, const char* help, const char* format = "%.2f")
{
    return {key, group, label, help, nullptr, &value, least, most, format, true};
}

constexpr Setting RegionFog(const char* key, const char* label, float& value)
{
    return Range(SettingGroup::Regions, key, label, value, 0.0f, 4.0f,
                 "Thickness of the fog there, on top of Density.");
}

constexpr Setting RegionSky(const char* key, const char* label, float& value)
{
    return Range(SettingGroup::Regions, key, label, value, 0.0f, 1.0f,
                 "How much the fog there takes the hue of the game's own fog: 0 = its own colours.");
}

constexpr Setting RegionLamps(const char* key, const char* label, float& value)
{
    return FineRange(SettingGroup::Regions, key, label, value, 0.0f, kMostRegionLamps,
                     "Glow of the lamps in the fog there, on top of Lamp glow.");
}

constexpr SettingGroup kFog = SettingGroup::Fog;
constexpr SettingGroup kLight = SettingGroup::Light;
constexpr SettingGroup kWater = SettingGroup::Water;
constexpr SettingGroup kUnderWater = SettingGroup::UnderWater;
constexpr SettingGroup kGrass = SettingGroup::Grass;
constexpr SettingGroup kColours = SettingGroup::Colours;

const Setting kSettings[] = {
    OnlyInIni("WorldFog", g_now.fog.enabled),
    OnlyInIni("ZoneFog", g_now.zoneFog.enabled),
    OnlyInIni("WaterSurface", g_now.water.enabled),
    OnlyInIni("FogMist", g_now.fog.mist),
    OnlyInIni("FogMistHeight", g_now.fog.mistHeight),
    OnlyInIni("FogHaze", g_now.fog.haze),
    OnlyInIni("FogHazeHeight", g_now.fog.hazeHeight),
    OnlyInIni("FogLightGlow", g_now.fog.lightGlow),

    Range(kFog, "Density", "Density", g_now.zoneFog.density, 0.0f, 4.0f, "Thickness of all fog in the air."),
    Range(kFog, "Haze", "Haze", g_now.zoneFog.haze, 0.0f, 2.0f, "The haze that fills the distance."),
    Range(kFog, "GroundFog", "Ground fog", g_now.zoneFog.groundFog, 0.0f, 2.0f,
          "Low fog on the ground. 0.6 keeps it as authored."),
    Range(kFog, "FarFog", "Far fog", g_now.zoneFog.farFog, 0.0f, 2.0f, "The wall of fog at the edge of the view."),
    Range(kFog, "Ambient", "Brightness", g_now.zoneFog.ambient, 0.0f, 4.0f, "How bright the fog is by itself."),
    Range(kFog, "NoiseAmount", "Patches", g_now.zoneFog.patchAmount, 0.0f, 1.0f, "Patches in the fog, 0 = even fog."),
    FineRange(kFog, "NoiseScale", "Patch fineness", g_now.zoneFog.patchScale, 0.001f, 1.0f,
              "Larger values make smaller patches.", "%.3f"),
    Range(kFog, "NoiseWindSpeed", "Patch drift", g_now.zoneFog.patchWind, 0.0f, 10.0f,
          "How fast the patches drift, 0 = still.", "%.2f yd/s"),
    Switch(kFog, "ClassicNoise", "Drifting banks", g_now.zoneFog.banks,
           "Large drifting banks where the fog data has them, mostly in storms."),
    Switch(kFog, "InteriorAware", "Thinner fog indoors", g_now.zoneFog.interiorAware,
           "Thin the fog as the camera goes into a building or cave."),
    Range(kFog, "InteriorDensity", "Fog left indoors", g_now.zoneFog.interiorDensity, 0.0f, 1.0f,
          "Share of the fog that stays 25 yards inside. Needs Thinner fog indoors."),
    Switch(kFog, "GlowCompensation", "Leave room for the game's glow", g_now.zoneFog.glowCompensation,
           "Keeps bright fog from being bleached white by the glow the game adds afterwards."),
    Switch(kFog, "FogHalfSize", "Work out at half size  (Ctrl+F3)", g_now.fog.halfSize,
           "Much cheaper for the graphics card. Off: full size."),
    Switch(kFog, "TransparentFog", "Flames and spells by their own distance  (Ctrl+F2)", g_now.fog.effectsApart,
           "Off: they take the fog of whatever stands behind them."),

    Range(kLight, "SunScatter", "Sun in the fog", g_now.zoneFog.sunScatter, 0.0f, 4.0f,
          "The sun's light in the fog, the halo around it."),
    Range(kLight, "MoonScatter", "Moon in the fog", g_now.zoneFog.moonScatter, 0.0f, 4.0f,
          "The moon's light in the fog at night."),
    Range(kLight, "GodRays", "Light shafts", g_now.zoneFog.shafts, 0.0f, 8.0f,
          "Shafts of light through trees and past buildings, 0 = off."),
    Switch(kLight, "LightShadow", "Things hide the sun's glow  (Ctrl+F5)", g_now.fog.lightShadow,
           "Hills, buildings and trees in front of the sun or moon hide its glow in the fog."),
    Switch(kLight, "LocalLights", "Lamps glow in the fog  (Ctrl+F8)", g_now.zoneFog.lamps,
           "Lamps, torches and fires light the fog around them."),
    Range(kLight, "LocalLightIntensity", "Lamp glow", g_now.zoneFog.lampIntensity, 0.0f, 8.0f,
          "Brightness of the lamps in the fog. Each region has its own share under Regions."),
    Range(kLight, "LocalLightPhase", "Lamp glow direction", g_now.zoneFog.lampPhase, -0.9f, 0.9f,
          "0 = evenly in all directions, above 0 = mostly between you and the lamp."),

    FineRange(kWater, "WaterClarity", "Clearness", g_now.water.clarity, 0.25f, 4.0f, "Larger = you see deeper."),
    Range(kWater, "WaterZoneColors", "Zone colours", g_now.water.zoneColours, 0.0f, 1.0f,
          "0 = the water's own colour, 1 = the zone's."),
    Range(kWater, "WaterReflections", "Reflections", g_now.water.reflections, 0.0f, 2.0f,
          "Strength of the reflections, 0 = none."),
    Range(kWater, "WaterReflectionWaviness", "Reflection waviness", g_now.water.waviness, 0.0f, 1.0f,
          "How much the waves bend the reflections, 0 = a mirror."),
    Range(kWater, "WaterSpecular", "Sun glint", g_now.water.glint, 0.0f, 4.0f, "Glint of the sun on the water."),
    Range(kWater, "WaterMoonGlint", "Moon glint", g_now.water.moonGlint, 0.0f, 10.0f,
          "Glint of the moon on the water, on top of Sun glint."),
    Range(kWater, "WaterGlintWidth", "Glint width", g_now.water.glintWidth, 0.0f, 10.0f, "How wide the glint spreads."),
    Range(kWater, "WaterWaves", "Waves", g_now.water.waves, 0.0f, 2.0f, "Height of the waves, 0 = flat."),
    Range(kWater, "WaterWind", "Wind", g_now.water.wind, 0.5f, 10.0f, "More wind makes longer and rougher waves."),
    Range(kWater, "WaterFoam", "Sea foam", g_now.water.seaFoam, 0.0f, 2.0f, "Foam on the sea and its shores."),
    Range(kWater, "WaterRiverFoam", "Lake and river foam", g_now.water.riverFoam, 0.0f, 4.0f,
          "Foam along the edges of lakes and rivers and in rapids."),
    Range(kWater, "WaterShoreSoftness", "Soft edges", g_now.water.shoreSoftness, 0.0f, 4.0f,
          "How softly the edge of lakes and rivers fades out, 0 = a hard edge."),
    Range(kWater, "WaterFlow", "River flow", g_now.water.current, 0.0f, 2.0f, "How fast rivers flow, 0 = still."),
    Range(kWater, "WaterRipples", "Wakes", g_now.ripples.strength, 0.0f, 2.0f,
          "Rings and wakes of players and creatures, 0 = none."),
    Range(kWater, "WaterRainRings", "Rain rings", g_now.ripples.rainStrength, 0.0f, 6.0f,
          "Rings of rain drops, 1 = as the game, 0 = none."),

    Switch(kUnderWater, "UnderwaterMedium", "The zone's own water", g_now.zoneFog.underwater,
           "Under water, draw the colour and thickness of each zone's water."),
    Range(kUnderWater, "UnderwaterDensity", "Thickness", g_now.zoneFog.underwaterDensity, 0.0f, 4.0f,
          "Lower = you see farther under water."),
    Range(kUnderWater, "UnderwaterBrightness", "Brightness", g_now.zoneFog.underwaterBrightness, 0.0f, 4.0f,
          "How bright the water around you is."),
    Range(kUnderWater, "UnderwaterSun", "Sunlight", g_now.zoneFog.underwaterSun, 0.0f, 4.0f,
          "How strongly the sun or moon lights the water around you."),
    Switch(kUnderWater, "UnderwaterBlur", "The game's blur", g_now.zoneFog.underwaterBlur,
           "Keep the blur the game lays over the picture under water. Off: a clear picture."),

    Switch(kGrass, "GrassWind", "Grass sways in the wind  (Ctrl+F4)", g_now.grass.wind, "Off: the game's own grass."),
    Range(kGrass, "GrassWindStrength", "Wind strength", g_now.grass.strength, 0.0f, 5.0f, "How far the grass sways."),
    Switch(kGrass, "GrassParting", "Grass parts around you", g_now.grass.parting,
           "The grass leans away from your character."),

    Range(kColours, "ColorGrading", "Zone brightness curve", g_now.grade.curve, 0.0f, 1.0f,
          "Strength of each area's own brightness curve, 0 = off."),
    Range(kColours, "WorldBrightness", "Brightness", g_now.grade.brightness, 0.0f, 1.0f, "0.5 = unchanged."),
    Range(kColours, "WorldContrast", "Contrast", g_now.grade.contrast, 0.0f, 1.0f, "0.5 = unchanged."),
    Range(kColours, "WorldGamma", "Gamma", g_now.grade.gamma, kMinWorldGamma, kMaxWorldGamma,
          "Above 1 lifts the dark shades, below 1 deepens them. 1 = unchanged."),

    RegionFog("AzerothDensity", "Old world: fog", g_now.zoneFog.azerothDensity),
    RegionSky("AzerothSkyColor", "Old world: sky", g_now.zoneFog.azerothSkyColour),
    RegionLamps("AzerothLocalLights", "Old world: lamps", g_now.zoneFog.azerothLamps),
    RegionFog("TBCStartDensity", "Blood elf, draenei: fog", g_now.zoneFog.startingZoneDensity),
    RegionSky("TBCStartSkyColor", "Blood elf, draenei: sky", g_now.zoneFog.startingZoneSkyColour),
    RegionLamps("TBCStartLocalLights", "Blood elf, draenei: lamps", g_now.zoneFog.startingZoneLamps),
    RegionFog("OutlandDensity", "Outland: fog", g_now.zoneFog.outlandDensity),
    RegionSky("OutlandSkyColor", "Outland: sky", g_now.zoneFog.outlandSkyColour),
    RegionLamps("OutlandLocalLights", "Outland: lamps", g_now.zoneFog.outlandLamps),
    RegionFog("NorthrendDensity", "Northrend: fog", g_now.zoneFog.northrendDensity),
    RegionSky("NorthrendSkyColor", "Northrend: sky", g_now.zoneFog.northrendSkyColour),
    RegionLamps("NorthrendLocalLights", "Northrend: lamps", g_now.zoneFog.northrendLamps),
    RegionFog("CataclysmDensity", "Cataclysm: fog", g_now.zoneFog.cataclysmDensity),
    RegionFog("KezanDensity", "Kezan: fog", g_now.zoneFog.kezanDensity),
    RegionSky("CataclysmSkyColor", "Cataclysm: sky", g_now.zoneFog.cataclysmSkyColour),
    RegionLamps("CataclysmLocalLights", "Cataclysm: lamps", g_now.zoneFog.cataclysmLamps),
    RegionFog("PandariaDensity", "Pandaria: fog", g_now.zoneFog.pandariaDensity),
    RegionSky("PandariaSkyColor", "Pandaria: sky", g_now.zoneFog.pandariaSkyColour),
    RegionLamps("PandariaLocalLights", "Pandaria: lamps", g_now.zoneFog.pandariaLamps),
};

constexpr size_t kSettingCount = sizeof(kSettings) / sizeof(kSettings[0]);

float g_saved[kSettingCount] = {};
float g_logged[kSettingCount] = {};

bool InPanel(const Setting& setting)
{
    return setting.group != SettingGroup::IniOnly;
}

float ValueOf(const Setting& setting)
{
    return setting.on ? (*setting.on ? 1.0f : 0.0f) : *setting.value;
}

void SetValue(const Setting& setting, float value)
{
    if (setting.on)
    {
        *setting.on = value != 0.0f;
    }
    else
    {
        *setting.value = value;
    }
}

void ReadOne(size_t index)
{
    const Setting& setting = kSettings[index];
    if (setting.on)
    {
        *setting.on = IniSwitch(g_iniPath, setting.key, *setting.on);
    }
    else
    {
        *setting.value = IniFloat(g_iniPath, setting.key, *setting.value);
    }
    g_saved[index] = ValueOf(setting);
    g_logged[index] = g_saved[index];
}

bool WriteOne(size_t index)
{
    const Setting& setting = kSettings[index];
    char text[32];
    std::snprintf(text, sizeof(text), setting.on ? "%.0f" : "%.6g", ValueOf(setting));
    if (!WritePrivateProfileStringA(kSection, setting.key, text, g_iniPath.c_str()))
    {
        VF_LOG_ERROR("mop: %s could not be written to %s, error %lu", setting.key, g_iniPath.c_str(), GetLastError());
        return false;
    }
    g_saved[index] = ValueOf(setting);
    VF_LOG_INFO("mop: saved %s=%s", setting.key, text);
    return true;
}
}

float IniFloat(const std::string& iniPath, const char* key, float fallback)
{
    char text[64] = {};
    const DWORD length =
        GetPrivateProfileStringA(kSection, key, "", text, static_cast<DWORD>(sizeof(text)), iniPath.c_str());
    if (length == 0)
    {
        return fallback;
    }
    const float value = static_cast<float>(std::atof(text));
    return std::isfinite(value) ? value : fallback;
}

bool IniSwitch(const std::string& iniPath, const char* key, bool fallback)
{
    return GetPrivateProfileIntA(kSection, key, fallback ? 1 : 0, iniPath.c_str()) != 0;
}

Settings& ReadSettings(const std::string& iniPath)
{
    g_iniPath = iniPath;
    for (size_t index = 0; index < kSettingCount; ++index)
    {
        ReadOne(index);
    }
    return g_now;
}

SettingList PanelSettings()
{
    return {kSettings, kSettingCount};
}

void ApplySettings()
{
    UpdateWorldFog(g_now.fog);
    UpdateZoneFog(g_now.zoneFog);
    UpdateWorldGrade(g_now.grade);
    UpdateWaterLook(g_now.water);
    UpdateRippleStep(g_now.ripples);
    UpdateGrassSway(g_now.grass);
}

void FlipSetting(const char* key)
{
    for (const Setting& setting : kSettings)
    {
        if (setting.on && std::strcmp(setting.key, key) == 0)
        {
            *setting.on = !*setting.on;
        }
    }
    ApplySettings();
    LogChangedSettings();
}

void LogChangedSettings()
{
    for (size_t index = 0; index < kSettingCount; ++index)
    {
        const float value = ValueOf(kSettings[index]);
        if (InPanel(kSettings[index]) && value != g_logged[index])
        {
            VF_LOG_INFO("mop: %s from %.6g to %.6g", kSettings[index].key, g_logged[index], value);
            g_logged[index] = value;
        }
    }
}

bool SettingsUnsaved()
{
    for (size_t index = 0; index < kSettingCount; ++index)
    {
        if (InPanel(kSettings[index]) && ValueOf(kSettings[index]) != g_saved[index])
        {
            return true;
        }
    }
    return false;
}

bool SaveSettings()
{
    bool saved = true;
    for (size_t index = 0; index < kSettingCount; ++index)
    {
        if (InPanel(kSettings[index]) && ValueOf(kSettings[index]) != g_saved[index])
        {
            saved = WriteOne(index) && saved;
        }
    }
    return saved;
}

void RevertSettings()
{
    for (size_t index = 0; index < kSettingCount; ++index)
    {
        if (InPanel(kSettings[index]))
        {
            SetValue(kSettings[index], g_saved[index]);
        }
    }
    ApplySettings();
    LogChangedSettings();
}
}
