#include <windows.h>

#include <cstdlib>
#include <string>

#include "client_image_18414.h"
#include "constant_scan.h"
#include "d3d11_entry.h"
#include "depth_access.h"
#include "depth_selection.h"
#include "depth_view_pass.h"
#include "grass_sway.h"
#include "lamp_data.h"
#include "light_archive.h"
#include "stage_one_pass.h"
#include "ripple_step.h"
#include "water_foam.h"
#include "water_look.h"
#include "water_waves.h"
#include "world_fog_pass.h"
#include "world_grade.h"
#include "world_grid_pass.h"
#include "zone_fog.h"
#include "../install_paths.h"
#include "../log.h"
#include "../noise_volume.h"

extern "C" __declspec(dllexport) int __cdecl mop_loader_anchor()
{
    return 1;
}

namespace
{
std::string ClientFolder()
{
    char path[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameA(nullptr, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        return std::string();
    }
    const std::string full(path, length);
    const size_t slash = full.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : full.substr(0, slash + 1);
}

void ReportInstall(mop::EntryHookResult result)
{
    const bool installed =
        result == mop::EntryHookResult::Installed || result == mop::EntryHookResult::InstalledAfterClient;
    if (!installed)
    {
        VF_LOG_ERROR("mop: Direct3D 11 entry hook not installed: %s", mop::DescribeEntryHookResult(result));
        return;
    }

    VF_LOG_INFO("mop: attached to build 18414 at base 0x%llX, image 0x%llX bytes",
                static_cast<unsigned long long>(mop::g_clientImage.base()),
                static_cast<unsigned long long>(mop::g_clientImage.imageSize()));
    VF_LOG_INFO("mop: Direct3D 11 entry hook %s, client library references %ld",
                mop::DescribeEntryHookResult(result), mop::ClientDirect3DReferenceCount());
}

float ProfileFloat(const std::string& iniPath, const char* key, float fallback)
{
    char value[64] = {};
    const DWORD length =
        GetPrivateProfileStringA("Luxvelum", key, "", value, static_cast<DWORD>(sizeof(value)), iniPath.c_str());
    if (length == 0)
    {
        return fallback;
    }
    return static_cast<float>(atof(value));
}

mop::StageOneSettings ReadSettings(const std::string& iniPath)
{
    mop::StageOneSettings settings;
    settings.enabled = GetPrivateProfileIntA("Luxvelum", "Enable", 1, iniPath.c_str()) != 0 &&
                       GetPrivateProfileIntA("Luxvelum", "StageOnePass", 1, iniPath.c_str()) != 0;
    settings.tint[0] = ProfileFloat(iniPath, "StageOneRed", settings.tint[0]);
    settings.tint[1] = ProfileFloat(iniPath, "StageOneGreen", settings.tint[1]);
    settings.tint[2] = ProfileFloat(iniPath, "StageOneBlue", settings.tint[2]);
    settings.tint[3] = ProfileFloat(iniPath, "StageOneStrength", settings.tint[3]);
    return settings;
}

mop::WorldFogSettings ReadFogSettings(const std::string& iniPath)
{
    mop::WorldFogSettings fog;
    fog.enabled = GetPrivateProfileIntA("Luxvelum", "Enable", 1, iniPath.c_str()) != 0 &&
                  GetPrivateProfileIntA("Luxvelum", "WorldFog", 0, iniPath.c_str()) != 0;
    fog.lightShadow = GetPrivateProfileIntA("Luxvelum", "LightShadow", 1, iniPath.c_str()) != 0;
    fog.halfSize = GetPrivateProfileIntA("Luxvelum", "FogHalfSize", 1, iniPath.c_str()) != 0;
    fog.mist = ProfileFloat(iniPath, "FogMist", fog.mist);
    fog.mistHeight = ProfileFloat(iniPath, "FogMistHeight", fog.mistHeight);
    fog.haze = ProfileFloat(iniPath, "FogHaze", fog.haze);
    fog.hazeHeight = ProfileFloat(iniPath, "FogHazeHeight", fog.hazeHeight);
    fog.lightGlow = ProfileFloat(iniPath, "FogLightGlow", fog.lightGlow);
    return fog;
}

mop::ZoneFogSettings ReadZoneFogSettings(const std::string& iniPath)
{
    mop::ZoneFogSettings fog;
    fog.enabled = GetPrivateProfileIntA("Luxvelum", "ZoneFog", 1, iniPath.c_str()) != 0;
    fog.glowCompensation = GetPrivateProfileIntA("Luxvelum", "GlowCompensation", 1, iniPath.c_str()) != 0;
    fog.interiorAware = GetPrivateProfileIntA("Luxvelum", "InteriorAware", 1, iniPath.c_str()) != 0;
    fog.banks = GetPrivateProfileIntA("Luxvelum", "ClassicNoise", 0, iniPath.c_str()) != 0;
    fog.underwater = GetPrivateProfileIntA("Luxvelum", "UnderwaterMedium", 1, iniPath.c_str()) != 0;
    fog.underwaterDensity = ProfileFloat(iniPath, "UnderwaterDensity", fog.underwaterDensity);
    fog.underwaterBrightness = ProfileFloat(iniPath, "UnderwaterBrightness", fog.underwaterBrightness);
    fog.underwaterSun = ProfileFloat(iniPath, "UnderwaterSun", fog.underwaterSun);
    fog.interiorDensity = ProfileFloat(iniPath, "InteriorDensity", fog.interiorDensity);
    fog.patchAmount = ProfileFloat(iniPath, "NoiseAmount", fog.patchAmount);
    fog.patchScale = ProfileFloat(iniPath, "NoiseScale", fog.patchScale);
    fog.patchWind = ProfileFloat(iniPath, "NoiseWindSpeed", fog.patchWind);
    fog.density = ProfileFloat(iniPath, "Density", fog.density);
    fog.haze = ProfileFloat(iniPath, "Haze", fog.haze);
    fog.groundFog = ProfileFloat(iniPath, "GroundFog", fog.groundFog);
    fog.farFog = ProfileFloat(iniPath, "FarFog", fog.farFog);
    fog.ambient = ProfileFloat(iniPath, "Ambient", fog.ambient);
    fog.sunScatter = ProfileFloat(iniPath, "SunScatter", fog.sunScatter);
    fog.moonScatter = ProfileFloat(iniPath, "MoonScatter", fog.moonScatter);
    fog.azerothDensity = ProfileFloat(iniPath, "AzerothDensity", fog.azerothDensity);
    fog.outlandDensity = ProfileFloat(iniPath, "OutlandDensity", fog.outlandDensity);
    fog.northrendDensity = ProfileFloat(iniPath, "NorthrendDensity", fog.northrendDensity);
    fog.startingZoneDensity = ProfileFloat(iniPath, "TBCStartDensity", fog.startingZoneDensity);
    fog.cataclysmDensity = ProfileFloat(iniPath, "CataclysmDensity", fog.cataclysmDensity);
    fog.kezanDensity = ProfileFloat(iniPath, "KezanDensity", fog.kezanDensity);
    fog.pandariaDensity = ProfileFloat(iniPath, "PandariaDensity", fog.pandariaDensity);
    fog.azerothSkyColour = ProfileFloat(iniPath, "AzerothSkyColor", fog.azerothSkyColour);
    fog.outlandSkyColour = ProfileFloat(iniPath, "OutlandSkyColor", fog.outlandSkyColour);
    fog.northrendSkyColour = ProfileFloat(iniPath, "NorthrendSkyColor", fog.northrendSkyColour);
    fog.startingZoneSkyColour = ProfileFloat(iniPath, "TBCStartSkyColor", fog.startingZoneSkyColour);
    fog.cataclysmSkyColour = ProfileFloat(iniPath, "CataclysmSkyColor", fog.cataclysmSkyColour);
    fog.pandariaSkyColour = ProfileFloat(iniPath, "PandariaSkyColor", fog.pandariaSkyColour);
    fog.lamps = GetPrivateProfileIntA("Luxvelum", "LocalLights", 1, iniPath.c_str()) != 0;
    fog.lampIntensity = ProfileFloat(iniPath, "LocalLightIntensity", fog.lampIntensity);
    fog.lampPhase = ProfileFloat(iniPath, "LocalLightPhase", fog.lampPhase);
    fog.azerothLamps = ProfileFloat(iniPath, "AzerothLocalLights", fog.azerothLamps);
    fog.outlandLamps = ProfileFloat(iniPath, "OutlandLocalLights", fog.outlandLamps);
    fog.northrendLamps = ProfileFloat(iniPath, "NorthrendLocalLights", fog.northrendLamps);
    fog.startingZoneLamps = ProfileFloat(iniPath, "TBCStartLocalLights", fog.startingZoneLamps);
    fog.cataclysmLamps = ProfileFloat(iniPath, "CataclysmLocalLights", fog.cataclysmLamps);
    fog.pandariaLamps = ProfileFloat(iniPath, "PandariaLocalLights", fog.pandariaLamps);
    fog.shafts = ProfileFloat(iniPath, "GodRays", fog.shafts);
    return fog;
}

mop::WorldGradeSettings ReadGradeSettings(const std::string& iniPath)
{
    mop::WorldGradeSettings grade;
    grade.curve = ProfileFloat(iniPath, "ColorGrading", grade.curve);
    grade.brightness = ProfileFloat(iniPath, "WorldBrightness", grade.brightness);
    grade.contrast = ProfileFloat(iniPath, "WorldContrast", grade.contrast);
    grade.gamma = ProfileFloat(iniPath, "WorldGamma", grade.gamma);
    return grade;
}

mop::WaterLookSettings ReadWaterSettings(const std::string& iniPath)
{
    mop::WaterLookSettings water;
    water.enabled = GetPrivateProfileIntA("Luxvelum", "WaterSurface", 1, iniPath.c_str()) != 0;
    water.clarity = ProfileFloat(iniPath, "WaterClarity", water.clarity);
    water.reflections = ProfileFloat(iniPath, "WaterReflections", water.reflections);
    water.glint = ProfileFloat(iniPath, "WaterSpecular", water.glint);
    water.zoneColours = ProfileFloat(iniPath, "WaterZoneColors", water.zoneColours);
    water.moonGlint = ProfileFloat(iniPath, "WaterMoonGlint", water.moonGlint);
    water.glintWidth = ProfileFloat(iniPath, "WaterGlintWidth", water.glintWidth);
    water.waves = ProfileFloat(iniPath, "WaterWaves", water.waves);
    water.wind = ProfileFloat(iniPath, "WaterWind", water.wind);
    water.waviness = ProfileFloat(iniPath, "WaterReflectionWaviness", water.waviness);
    water.seaFoam = ProfileFloat(iniPath, "WaterFoam", water.seaFoam);
    water.riverFoam = ProfileFloat(iniPath, "WaterRiverFoam", water.riverFoam);
    water.shoreSoftness = ProfileFloat(iniPath, "WaterShoreSoftness", water.shoreSoftness);
    water.current = ProfileFloat(iniPath, "WaterFlow", water.current);
    return water;
}

mop::GrassSettings ReadGrassSettings(const std::string& iniPath)
{
    mop::GrassSettings grass;
    grass.wind = GetPrivateProfileIntA("Luxvelum", "Enable", 1, iniPath.c_str()) != 0 &&
                 GetPrivateProfileIntA("Luxvelum", "GrassWind", 1, iniPath.c_str()) != 0;
    grass.parting = GetPrivateProfileIntA("Luxvelum", "GrassParting", 1, iniPath.c_str()) != 0;
    grass.strength = ProfileFloat(iniPath, "GrassWindStrength", grass.strength);
    return grass;
}

DWORD WINAPI InstallThread(LPVOID)
{
    ReportInstall(mop::InstallD3d11EntryHook());
    PrepareAuthoredNoise();
    mop::PrepareWaterWaves();
    mop::PrepareWaterFoam();
    return 0;
}

void StartLuxvelum()
{
    const InstallPaths paths = ClientInstallPaths(ClientFolder());
    LogOpen(paths.log.c_str());
    LogSetLevel(static_cast<int>(LogLevel::Debug));
    VF_LOG_INFO("mop: Luxvelum64 attached in %s, logging to %s", ClientFolder().c_str(), LogPath());

    const mop::StageOneSettings settings = ReadSettings(paths.ini);
    mop::ConfigureStageOnePass(settings);
    const bool depthAccess = GetPrivateProfileIntA("Luxvelum", "DepthAccess", 1, paths.ini.c_str()) != 0;
    mop::AllowDepthAccess(depthAccess);
    mop::AllowDepthSnapshot(GetPrivateProfileIntA("Luxvelum", "DepthSnapshot", 1, paths.ini.c_str()) != 0);
    const bool depthView =
        depthAccess && GetPrivateProfileIntA("Luxvelum", "StageTwoDepthView", 0, paths.ini.c_str()) != 0;
    mop::EnableDepthView(depthView);
    const bool worldGrid =
        depthAccess && GetPrivateProfileIntA("Luxvelum", "StageThreeWorldGrid", 0, paths.ini.c_str()) != 0;
    mop::EnableWorldGrid(worldGrid);
    mop::WorldFogSettings fog = ReadFogSettings(paths.ini);
    fog.enabled = fog.enabled && depthAccess;
    mop::ConfigureWorldFog(fog);
    VF_LOG_INFO("mop: fog %s, mist %.4f over %.0f yards, haze %.4f over %.0f yards, light glow %.2f",
                fog.enabled ? "on" : "off", fog.mist, fog.mistHeight, fog.haze, fog.hazeHeight, fog.lightGlow);
    if (fog.enabled)
    {
        const mop::ZoneFogSettings zoneFog = ReadZoneFogSettings(paths.ini);
        mop::ConfigureZoneFog(zoneFog, paths.fogData, paths.shippedZoneHalo, paths.zoneHalo);
        if (zoneFog.enabled && zoneFog.lamps)
        {
            mop::LoadLampData(paths.lampData);
        }
        mop::ConfigureWorldGrade(ReadGradeSettings(paths.ini));
        mop::ConfigureWaterLook(ReadWaterSettings(paths.ini), paths.waterData, paths.waterRegions, paths.waterFlow);
        mop::ConfigureRippleStep(ProfileFloat(paths.ini, "WaterRipples", 0.5f),
                                 ProfileFloat(paths.ini, "WaterRainRings", 2.5f));
    }
    mop::ConfigureGrassSway(ReadGrassSettings(paths.ini));
    mop::AllowConstantScan(GetPrivateProfileIntA("Luxvelum", "ConstantScan", 0, paths.ini.c_str()) != 0);
    VF_LOG_INFO("mop: settings from %s, Stage 1 pass %s, tint %.2f %.2f %.2f at %.2f, depth view %s",
                paths.ini.c_str(), settings.enabled ? "on" : "off", settings.tint[0], settings.tint[1],
                settings.tint[2], settings.tint[3], depthView ? "on" : "off");
    VF_LOG_INFO("mop: depth access %s, world grid %s", depthAccess ? "on" : "off", worldGrid ? "on" : "off");

    mop::AllowLightArchive(GetPrivateProfileIntA("Luxvelum", "DarkerNights", 1, paths.ini.c_str()) != 0);

    HANDLE thread = CreateThread(nullptr, 0, &InstallThread, nullptr, 0, nullptr);
    if (thread)
    {
        CloseHandle(thread);
    }
    else
    {
        VF_LOG_ERROR("mop: the install thread could not be created");
    }
}
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(instance);
        StartLuxvelum();
    }
    return TRUE;
}
