#pragma once

#include <windows.h>

#include <cstdint>

namespace mop
{
constexpr uint32_t kClientTimestamp = 0x539B64F3;
constexpr uintptr_t kClientPreferredImageBase = 0x140000000ull;

constexpr uintptr_t kLoadedOnceRva = 0x0129F600;
constexpr uintptr_t kD3d11ModuleRva = 0x0129F608;
constexpr uintptr_t kDxgiModuleRva = 0x0129F610;
constexpr uintptr_t kD3d11CreateDeviceRva = 0x0129F618;
constexpr uintptr_t kCreateDXGIFactory1Rva = 0x0129F620;

constexpr uintptr_t kLoadD3dLibRva = 0x0011D6F0;
constexpr uintptr_t kCreateDeviceRva = 0x0011EDBD;
constexpr uintptr_t kDeviceSetFormatRva = 0x00120520;

constexpr uintptr_t kOpenArchiveRva = 0x0001C3F0;
constexpr uintptr_t kArchiveFlagsRva = 0x0118100C;
constexpr uintptr_t kArchiveCountRva = 0x01273528;
constexpr uintptr_t kLightTableRowsRva = 0x0135E798;

constexpr uintptr_t kGameMinuteRva = 0x0135F010;
constexpr uintptr_t kGameHourRva = 0x0135F014;
constexpr uintptr_t kInWorldRva = 0x014A2076;
constexpr uintptr_t kDeathEffectRva = 0x014A13A8;
constexpr uintptr_t kGlowEffectRva = 0x014A13A0;
constexpr uintptr_t kEffectPassCount = 0x10;
constexpr uintptr_t kEffectPasses = 0x18;
constexpr unsigned kGlowLastPass = 2;
constexpr uintptr_t kGlowWavePass = 0x30;
constexpr uintptr_t kPassColour = 8;
constexpr uintptr_t kMainScreenEffectRva = 0x0164E3F8;
constexpr uintptr_t kZoneIdRva = 0x014A214C;
constexpr uintptr_t kMapIdRva = 0x014A21E0;

constexpr uintptr_t kWorldRva = 0x01573150;
constexpr uintptr_t kOwnCharacterRva = 0x0157C3C0;
constexpr uintptr_t kWorldModelScene = 0x30;
constexpr uintptr_t kSceneLampBuckets = 0x80;
constexpr unsigned kSceneLampBucketCount = 1024;

constexpr uintptr_t kSkyRva = 0x0164C0D8;
constexpr uintptr_t kSkyDayFraction = 0x10;
constexpr uintptr_t kSkyCentre = 0x18;
constexpr uintptr_t kSkyLookDirection = 0x30;
constexpr uintptr_t kSkyLiquid = 0x3C;
constexpr uintptr_t kSkyLiquidAbove = 0x40;
constexpr uintptr_t kSkyStorm = 0x58;
constexpr uintptr_t kSkyIndoorBlend = 0xE4;
constexpr uintptr_t kSkyInBuilding = 0x174;
constexpr uintptr_t kSkyInRoom = 0x1A8;
constexpr uintptr_t kSkyAmbientLight = 0x1B0;
constexpr uintptr_t kSkyDirectLight = 0x1B4;
constexpr uintptr_t kSkyColours = 0x1BC;
constexpr uintptr_t kSkySunColour = 0x1D4;
constexpr uintptr_t kSkyGlow = 0x208;
constexpr uintptr_t kSkySun = 0x6B8;
constexpr uintptr_t kSkyMoon = 0x6E0;

constexpr uintptr_t kGraphicsDeviceRva = 0x01298218;
constexpr uintptr_t kDeviceStates = 0x27F8;
constexpr uintptr_t kDeviceStateSize = 0x18;
constexpr uintptr_t kVertexShaderState = 0x4D;
constexpr uintptr_t kPixelShaderState = 0x51;
constexpr uintptr_t kWaterFogShaderRva = 0x0136A9F0;
constexpr uintptr_t kWaterBelowShaderRva = 0x0136A9F8;
constexpr uintptr_t kWaterAboveShaderRva = 0x0136AA00;
constexpr uintptr_t kGrassShaderRva = 0x0157D4F8;
constexpr uintptr_t kGrassDepthShaderRva = 0x0157D508;
constexpr uintptr_t kRippleSpreadShaderRva = 0x013695A0;
constexpr uintptr_t kRippleDiscShaderRva = 0x013695B0;
constexpr uintptr_t kRipplePictureRva = 0x013694B8;
constexpr uintptr_t kRippleStepRva = 0x013694C0;
constexpr uintptr_t kRippleTexelsRva = 0x013694C8;
constexpr uintptr_t kRippleBlendRva = 0x013694D0;
constexpr uintptr_t kRippleLastStepRva = 0x013694D8;
constexpr uintptr_t kRippleWindowCountRva = 0x0136953C;
constexpr uintptr_t kRippleCornerRva = 0x01369648;
constexpr uintptr_t kRippleCornerSize = 0xC;
constexpr uintptr_t kRippleYardsRva = 0x01369660;
constexpr uintptr_t kRippleYardsSize = 8;
constexpr uintptr_t kRipplePassingDiscsRva = 0x013696D0;
constexpr uintptr_t kRippleUnitDiscsRva = 0x01369710;
constexpr uintptr_t kRippleListSize = 0x20;
constexpr uintptr_t kRippleListEntries = 8;
constexpr uintptr_t kEffectVariantCount = 0x58;
constexpr uintptr_t kEffectVariants = 0x60;
constexpr uintptr_t kShaderSize = 0x38;
constexpr uintptr_t kShaderConstantBytes = 0x1C;
constexpr uintptr_t kEffectName = 0x28;
constexpr uintptr_t kShaderTablesRva = 0x0129F350;
constexpr uintptr_t kShaderTableSize = 0x50;
constexpr uintptr_t kShaderTableBuckets = 0x30;
constexpr uintptr_t kShaderTableMask = 0x48;
constexpr uintptr_t kShaderBucketSize = 0x18;
constexpr uintptr_t kShaderBucketFirst = 0x10;
constexpr uintptr_t kShaderLinkNext = 8;
constexpr uintptr_t kVertexShaderType = 0;
constexpr uintptr_t kPixelShaderType = 4;
constexpr uintptr_t kShaderConstantsRva = 0x01298230;
constexpr uintptr_t kShaderConstantsSize = 0x1010;
constexpr uintptr_t kSolidWorldRva = 0x00A0D301;
constexpr uintptr_t kAfterSeeThroughWorldRva = 0x00A0D309;
constexpr uintptr_t kSeeThroughWorldCalls = 0x70;
constexpr uintptr_t kSeeThroughWorldRva = 0x00A0CB70;
constexpr uintptr_t kSeeThroughWorldEndRva = 0x00A0CEE6;
constexpr uintptr_t kModelsAfterWaterRva = 0x00A0CD7C;
constexpr uintptr_t kLastModelsRva = 0x00A0CD8A;
constexpr uintptr_t kAfterLastModelsRva = 0x00A0CD9C;
constexpr uintptr_t kAfterTheWorldRva = 0x00A0D312;

class ClientImage18414
{
public:
    bool Attach();

    bool attached() const { return attached_; }
    uintptr_t base() const { return base_; }
    uintptr_t imageSize() const { return imageSize_; }

    uintptr_t Resolve(uintptr_t rva) const { return base_ + rva; }

    template <typename T>
    T* At(uintptr_t rva) const
    {
        return reinterpret_cast<T*>(base_ + rva);
    }

    bool Contains(uintptr_t address) const { return address >= base_ && address < base_ + imageSize_; }

private:
    bool TimestampMatches() const;

    uintptr_t base_ = 0;
    uintptr_t imageSize_ = 0;
    bool attached_ = false;
};

extern ClientImage18414 g_clientImage;
}
