#include "live_panel.h"

#include "settings.h"
#include "water_surface.h"
#include "../zone_halo.h"

#include "imgui.h"

#include <algorithm>

namespace mop
{
namespace
{
constexpr float kWidthInLines = 30.0f;
constexpr float kHeightInLines = 42.0f;
constexpr float kLeastWidthInLines = 20.0f;
constexpr float kLeastHeightInLines = 16.0f;
constexpr float kMarginInLines = 2.0f;
constexpr float kLabelWidthInLines = 14.0f;
constexpr float kLabelShare = 0.5f;
constexpr float kFooterLines = 1.6f;
const ImVec4 kErrorColour = {1.0f, 0.4f, 0.4f, 1.0f};
const char* const kWaterViews[] = {"Ours", "The game's own", "Depth test"};

struct Section
{
    SettingGroup group;
    const char* title;
    bool openAtFirst;
};

constexpr Section kSections[] = {
    {SettingGroup::Fog, "Fog", true},
    {SettingGroup::Light, "Sun, moon and lamps", true},
    {SettingGroup::Water, "Water", true},
    {SettingGroup::UnderWater, "Under water", false},
    {SettingGroup::Grass, "Grass", false},
    {SettingGroup::Colours, "Colours", false},
    {SettingGroup::Regions, "Regions", false},
};

bool g_saveFailed = false;

bool DrawSetting(const Setting& setting)
{
    ImGui::PushID(setting.key);
    const ImGuiSliderFlags flags =
        ImGuiSliderFlags_AlwaysClamp | (setting.fineAtLow ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None);
    const bool changed = setting.on ? ImGui::Checkbox(setting.label, setting.on)
                                    : ImGui::SliderFloat(setting.label, setting.value, setting.least, setting.most,
                                                         setting.format, flags);
    ImGui::SetItemTooltip("%s", setting.help);
    ImGui::PopID();
    return changed;
}

bool DrawSection(const Section& section)
{
    if (!ImGui::CollapsingHeader(section.title, section.openAtFirst ? ImGuiTreeNodeFlags_DefaultOpen : 0))
    {
        return false;
    }
    bool changed = false;
    for (const Setting& setting : PanelSettings())
    {
        if (setting.group == section.group)
        {
            changed = DrawSetting(setting) || changed;
        }
    }
    return changed;
}

void DrawFogSwitch(const char* label, FogSwitch part)
{
    bool on = FogSwitchOn(part);
    if (ImGui::Checkbox(label, &on))
    {
        FlipFogSwitch(part);
    }
}

void DrawComparisons()
{
    if (!ImGui::CollapsingHeader("Compare", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }
    ImGui::TextDisabled("Not saved, back to normal at the next start.");
    DrawFogSwitch("Fog  (Ctrl+F11)", FogSwitch::Fog);
    DrawFogSwitch("Zones' own fog  (Ctrl+F10)", FogSwitch::ZoneFog);
    DrawFogSwitch("Light shafts  (Ctrl+F7)", FogSwitch::Shafts);
    bool graded = WorldGradeShown();
    if (ImGui::Checkbox("Colours  (Ctrl+F6)", &graded))
    {
        SwitchWorldGrade();
    }
    DrawFogSwitch("Storm fog in any weather  (Ctrl+F9)", FogSwitch::StormTest);
    int view = static_cast<int>(ShownWaterView());
    if (ImGui::Combo("Water  (Ctrl+F12)", &view, kWaterViews, IM_ARRAYSIZE(kWaterViews)))
    {
        ShowWaterView(static_cast<WaterView>(view));
    }
}

bool DrawZoneFactor(const char* label, float& value, const char* help, bool& released)
{
    const bool changed = ImGui::SliderFloat(label, &value, 0.0f, kZoneHaloMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SetItemTooltip("%s", help);
    released = ImGui::IsItemDeactivatedAfterEdit() || released;
    return changed;
}

void DrawThisZone()
{
    if (!ImGui::CollapsingHeader("This zone", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }
    ZoneHaloBook& book = GlobalZoneHalo();
    const ZoneHaloView view = book.Current();
    if (view.zoneId <= 0)
    {
        ImGui::TextDisabled("No zone yet");
        return;
    }
    ImGui::TextDisabled("Zone %d. Saved for this zone when you let go.", view.zoneId);
    ZoneHaloFactors factors = view.factors;
    bool released = false;
    bool changed = DrawZoneFactor("Fog here", factors.density, "Thickness of the fog here, 0 = none.", released);
    changed |= DrawZoneFactor("Sun in the fog here", factors.sun, "The sun's halo in this zone.", released);
    changed |= DrawZoneFactor("Moon in the fog here", factors.moon, "The moon's halo in this zone.", released);
    if (changed)
    {
        book.Edit(factors);
    }
    if (released)
    {
        g_saveFailed = !book.SaveCurrent();
    }
    ImGui::BeginDisabled(view.source != ZoneHaloSource::Own);
    if (ImGui::Button("Reset this zone"))
    {
        book.ForgetCurrent();
    }
    ImGui::EndDisabled();
}

void PlaceWindow()
{
    const float line = ImGui::GetFontSize();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const float margin = kMarginInLines * line;
    const ImVec2 least(kLeastWidthInLines * line, kLeastHeightInLines * line);
    const ImVec2 most(std::max(display.x - margin, least.x), std::max(display.y - margin, least.y));
    const float height = std::max(least.y, std::min(kHeightInLines * line, display.y - 2.0f * margin));
    ImGui::SetNextWindowPos(ImVec2(margin, margin), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(kWidthInLines * line, height), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(least, most);
}

void DrawFooter()
{
    ImGui::Separator();
    const bool unsaved = SettingsUnsaved();
    ImGui::BeginDisabled(!unsaved);
    if (ImGui::Button("Save"))
    {
        g_saveFailed = !SaveSettings();
    }
    ImGui::SameLine();
    if (ImGui::Button("Undo changes"))
    {
        RevertSettings();
    }
    ImGui::SetItemTooltip("Back to what was saved last.");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (g_saveFailed)
    {
        ImGui::TextColored(kErrorColour, "Could not write the file");
        return;
    }
    ImGui::TextDisabled("%s", unsaved ? "Not saved yet" : "Saved");
}

void DrawContents()
{
    ImGui::BeginChild("Settings", ImVec2(0.0f, -kFooterLines * ImGui::GetFrameHeightWithSpacing()));
    const float labels =
        std::min(kLabelWidthInLines * ImGui::GetFontSize(), kLabelShare * ImGui::GetContentRegionAvail().x);
    ImGui::PushItemWidth(-labels);
    DrawComparisons();
    DrawThisZone();
    bool changed = false;
    for (const Section& section : kSections)
    {
        changed = DrawSection(section) || changed;
    }
    ImGui::PopItemWidth();
    ImGui::EndChild();
    if (changed)
    {
        ApplySettings();
    }
    if (!ImGui::IsAnyItemActive())
    {
        LogChangedSettings();
    }
}
}

void DrawLivePanel(bool& open)
{
    PlaceWindow();
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNavInputs;
    if (ImGui::Begin("Luxvelum  (Insert)###Luxvelum", &open, flags))
    {
        DrawContents();
        DrawFooter();
    }
    ImGui::End();
}
}
