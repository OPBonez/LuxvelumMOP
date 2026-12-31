#pragma once

#include "grass_sway.h"
#include "ripple_step.h"
#include "water_look.h"
#include "world_fog_pass.h"
#include "world_grade.h"
#include "zone_fog.h"

#include <string>

namespace mop
{
struct Settings
{
    WorldFogSettings fog;
    ZoneFogSettings zoneFog;
    WorldGradeSettings grade;
    WaterLookSettings water;
    RippleSettings ripples;
    GrassSettings grass;
};

enum class SettingGroup
{
    IniOnly,
    Fog,
    Light,
    Water,
    UnderWater,
    Grass,
    Colours,
    Regions
};

struct Setting
{
    const char* key;
    SettingGroup group;
    const char* label;
    const char* help;
    bool* on;
    float* value;
    float least;
    float most;
    const char* format;
    bool fineAtLow;
};

struct SettingList
{
    const Setting* first;
    size_t count;

    const Setting* begin() const { return first; }
    const Setting* end() const { return first + count; }
};

float IniFloat(const std::string& iniPath, const char* key, float fallback);
bool IniSwitch(const std::string& iniPath, const char* key, bool fallback);

Settings& ReadSettings(const std::string& iniPath);
SettingList PanelSettings();
void ApplySettings();
void FlipSetting(const char* key);
void LogChangedSettings();
bool SettingsUnsaved();
bool SaveSettings();
void RevertSettings();
}
