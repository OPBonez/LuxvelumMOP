#include <windows.h>

#include <string>

#include "client_image_18414.h"
#include "constant_scan.h"
#include "d3d11_entry.h"
#include "depth_access.h"
#include "depth_selection.h"
#include "depth_view_pass.h"
#include "lamp_data.h"
#include "light_archive.h"
#include "panel_host.h"
#include "settings.h"
#include "stage_one_pass.h"
#include "water_foam.h"
#include "water_waves.h"
#include "world_grid_pass.h"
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

mop::StageOneSettings ReadStageOne(const std::string& iniPath, bool enabled)
{
    mop::StageOneSettings settings;
    settings.enabled = enabled && mop::IniSwitch(iniPath, "StageOnePass", true);
    settings.tint[0] = mop::IniFloat(iniPath, "StageOneRed", settings.tint[0]);
    settings.tint[1] = mop::IniFloat(iniPath, "StageOneGreen", settings.tint[1]);
    settings.tint[2] = mop::IniFloat(iniPath, "StageOneBlue", settings.tint[2]);
    settings.tint[3] = mop::IniFloat(iniPath, "StageOneStrength", settings.tint[3]);
    return settings;
}

void StartFog(const mop::Settings& settings, const InstallPaths& paths)
{
    mop::ConfigureZoneFog(settings.zoneFog, paths.fogData, paths.shippedZoneHalo, paths.zoneHalo);
    if (settings.zoneFog.enabled)
    {
        mop::LoadLampData(paths.lampData);
    }
    mop::ConfigureWorldGrade(settings.grade);
    mop::ConfigureWaterLook(settings.water, paths.waterData, paths.waterRegions, paths.waterFlow);
    mop::ConfigureRippleStep(settings.ripples);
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

    const bool enabled = mop::IniSwitch(paths.ini, "Enable", true);
    const mop::StageOneSettings stageOne = ReadStageOne(paths.ini, enabled);
    mop::ConfigureStageOnePass(stageOne);
    const bool depthAccess = mop::IniSwitch(paths.ini, "DepthAccess", true);
    mop::AllowDepthAccess(depthAccess);
    mop::AllowDepthSnapshot(mop::IniSwitch(paths.ini, "DepthSnapshot", true));
    const bool depthView = depthAccess && mop::IniSwitch(paths.ini, "StageTwoDepthView", false);
    mop::EnableDepthView(depthView);
    const bool worldGrid = depthAccess && mop::IniSwitch(paths.ini, "StageThreeWorldGrid", false);
    mop::EnableWorldGrid(worldGrid);

    mop::Settings& settings = mop::ReadSettings(paths.ini);
    mop::WorldFogSettings& fog = settings.fog;
    fog.enabled = fog.enabled && enabled && depthAccess;
    settings.grass.wind = settings.grass.wind && enabled;
    mop::ConfigureWorldFog(fog);
    VF_LOG_INFO("mop: fog %s, mist %.4f over %.0f yards, haze %.4f over %.0f yards, light glow %.2f",
                fog.enabled ? "on" : "off", fog.mist, fog.mistHeight, fog.haze, fog.hazeHeight, fog.lightGlow);
    if (fog.enabled)
    {
        StartFog(settings, paths);
    }
    mop::ConfigureGrassSway(settings.grass);
    mop::AllowPanel(fog.enabled && mop::IniSwitch(paths.ini, "Overlay", true));
    mop::AllowConstantScan(mop::IniSwitch(paths.ini, "ConstantScan", false));
    VF_LOG_INFO("mop: settings from %s, Stage 1 pass %s, tint %.2f %.2f %.2f at %.2f, depth view %s",
                paths.ini.c_str(), stageOne.enabled ? "on" : "off", stageOne.tint[0], stageOne.tint[1],
                stageOne.tint[2], stageOne.tint[3], depthView ? "on" : "off");
    VF_LOG_INFO("mop: depth access %s, world grid %s", depthAccess ? "on" : "off", worldGrid ? "on" : "off");

    mop::AllowLightArchive(mop::IniSwitch(paths.ini, "DarkerNights", true));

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
