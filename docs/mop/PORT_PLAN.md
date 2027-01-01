# Porting Luxvelum to Mists of Pandaria 5.4.8

## What this port is

Luxvelum draws volumetric fog and water in the 3.3.5a (12340) client through a **32-bit Direct3D 9** DLL: it wraps
the D3D9 device, retargets engine call sites with x86 thunks and renders `ps_3_0` passes. The target chosen on
29 December 2026 is the **64-bit Direct3D 11** client, `Wow-64-rebuffed.exe` of build 18414.

Between those two there is almost no code in common. What carries over is the design — the pass structure, the fog
model, the data formats and the hard-won doctrine in `AGENTS.md` and `HANDOVER.md`. What does not carry over:

| Subsystem | 3.3.5a | 5.4.8 target | Carries over |
|---|---|---|---|
| Device wrapper | `d3d9_wrap`, `IDirect3DDevice9` | `ID3D11Device` + `ID3D11DeviceContext` + `IDXGISwapChain` | design only |
| Depth access | INTZ, RESZ, NVAPI (`msaa_depth`) | `D3D11_BIND_SHADER_RESOURCE` on the depth texture, or a resolve copy | design only |
| Shaders | ~45 `ps_3_0` / `vs_3_0` | `ps_5_0` / `vs_5_0`, compute available | the maths, not the code |
| Hooks | x86 call-site thunks | x64 thunks, 5-byte relative jumps no longer reach | design only |
| Client addresses | 259 absolute, base `0x400000` fixed | RVAs resolved at run time, `DYNAMICBASE` set | none |
| Fog and water data | `data/*.bin` from 3.3.5 DBCs + Forever kit | fog covers Cataclysm and Pandaria, under water too; the surface data does not | formats carry over |
| Config, logging, overlay | `config`, `log`, `overlay`, ImGui | mostly portable C++ | most of it |

The honest summary: this is a rewrite of the rendering half against a reused design, not a translation.

## Decisions taken

- **Target** `Wow-64-rebuffed.exe`, build 18414, Direct3D 11, 64-bit. See `docs/mop/CLIENT_18414.md`.
- **Addresses are RVAs.** The client sets `DYNAMICBASE`; `mop::ClientImage18414` resolves every address against the
  running module base and refuses an image whose `TimeDateStamp` is not `0x539B64F3`.
- **Everything is derived from the raw binary.** No offset dumps and no disassembler database; `tools/mop/` does the
  analysis, anchored on the client's own assert and log strings and on the `.pdata` function table.
- **Fog first, in stages.** Each stage ends in something testable in the game.
- **Development on `mop-dev`.** `albert-main` stays at upstream `Stormhand-dev/Luxvelum` so upstream fixes can still
  be taken one by one, as `HANDOVER.md` requires.

## Stages

### Stage 0 — the DLL loads and owns the device *(done, tested in the game)*

Prove the foundation before any rendering.

- [x] Identify the target image, its ASLR behaviour and the rebuffed patches
- [x] Build the analysis toolkit: `tools/mop/client_image.py`, `function_table.py`, `xref_index.py`
- [x] Find `CGxDeviceD3d11::ILoadD3dLib` and the four Direct3D globals — the hook point
- [x] Find the device-creation call and establish that `ppDevice` and `ppImmediateContext` come from the call
- [x] `mop::ClientImage18414`, the RVA resolver with the timestamp guard
- [x] Install CMake and get an x64 configuration building a stub `Luxvelum64.dll`
- [x] A loader: `version.dll` proxy, x64 — rewritten without the 32-bit `__asm` thunks, as typed forwarders
- [x] Hook `kD3d11CreateDeviceRva`, capture the device and context, log them, pass the call through
- [x] `tools/mop/verify_offsets.py`, the offline guard over every address Stage 0 relies on
- [x] **Tested in the game, 29 December 2026.** The client attached at base `0x7FF655080000`, the hook installed
      before the client loaded Direct3D, and three `D3D11CreateDevice` calls were intercepted: a capability probe,
      the rendering device and a throwaway for format enumeration. The game played and shut down normally.
      `docs/mop/CLIENT_18414.md` holds the sequence.

### Stage 1 — a pass of our own on the screen *(done, tested in the game)*

- [x] Wrap `CreateDXGIFactory1` and `IDXGIFactory::CreateSwapChain` — this, not the order of the device calls, is
      what identifies the rendering device among the three
- [x] Hook `IDXGISwapChain::Present` and `ResizeBuffers` through the swap chain's vtable
- [x] Full-screen triangle, a `ps_5_0` tint, with the pipeline state saved and restored around it
- [x] Resources rebuilt when the device changes, and the back-buffer view dropped before `ResizeBuffers`
- [x] **Tested in the game, 29 December 2026:** the tint draws over 2384x1490, the client's own rendering is
      unaffected, and `StageOnePass=0` switches it off. The swap chain identified the rendering device as the
      second of the three created.

### Stage 2 — depth *(done, tested in the game)*

The one real unknown of the early stages, and the cheapest in the end. Under D3D9 it cost Luxvelum the whole
`msaa_depth` module, with NVAPI and RESZ paths; under D3D11 the client hands it over.

- [x] Hook `CreateTexture2D` to give a depth-stencil a typeless format and `D3D11_BIND_SHADER_RESOURCE`, and
      `CreateDepthStencilView` to supply the format a typeless resource cannot infer
- [x] Track the buffers the client already makes readable, which on the owner's settings is all of them
- [x] Pick scene depth by the swap chain's size, which separates it from the square shadow maps
- [x] Hold tracked buffers by a reference, release a buffer when one of the same size supersedes it, and track
      only buffers shaped like the swap chain, since the scene depth is remade on every resize
- [x] **Tested in the game, 29 December 2026:** the depth view drew from the 2384x1490 scene depth. The owner's
      client runs without MSAA at present, so the multisampled path is written but untested.

### Stage 3 — frame inputs *(next)*

Here the real reverse engineering begins: the work that `engine.cpp`'s 148 addresses represent.

- [x] Camera position, view and projection matrices, from the client's frame buffer
- [x] Map id, zone id and server clock, found by static analysis; far clip from the projection
- [x] **Tested in the game, 30 December 2026:** the logged map, zone and clock match the game
- [ ] Zone fog colour and distance, light direction: read from the same buffer, not yet confirmed in the game
- [x] **Tested in the game, 30 December 2026:** the world grid stays pinned to the ground while the player and
      camera move, and leaves the distant mountains alone
- [ ] **Test:** logged values that track the game — sun angle against game time, fog colour against zone

### Stage 4 — the fog itself

- [x] A first fog, `world_fog_pass`: two height layers in the client's own fog colour, solved in closed form and
      drawn before the interface. It proves the placement; the authored fog replaces its look. **Tested in the game,
      30 December 2026:** steady at rest and in motion, behind and inside tents, and off the interface
- [x] `fog_data` and `zone_halo` compile unchanged; `zone_fog` carries over the layer conversion of `fog_model`, and
      `mp_zone_fog` marches the layers and blends in linear light. Checked offline against the 3.3.5a log
- [ ] **Test:** the zone fog in Mulgore and Elwynn. Its look was judged correct, and a white
      cone at certain angles is fixed and confirmed
- [x] Storm fog, and the glow around the drawn sun and moon instead of the shading light
- [x] The match with the client's direct light, and the allowance for its glow
- [ ] **Test:** the fog thickens with rain, and the glow surrounds the sun without burning out
- [x] Drifting banks and patches, `mp_fog_noise` and `noise_textures`
- [x] **Tested in the game, 30 December 2026:** storm fog drifts in banks, without flicker or stripes. Seen with
      Ctrl+F9, which shows the storm fog in any weather
- [x] Thinner fog indoors, from the client's own indoor blend (`InteriorAware`, `InteriorDensity`)
- [x] The game's own camera stands in where no buffer carries one, and the indoor blend is eased
- [x] **Tested in the game, 30 December 2026:** the fog thins gradually on the way into a building and returns on the way
      out, without a jump, and is still drawn deep inside. The first run failed this: the fog went out entirely in the
      Goldshire inn
- [x] Noise is no longer sampled where it cannot show
- [x] **Tested in the game, 30 December 2026:** storm fog looks right and costs 3.2 to 3.8 ms, down from 4.3 to 6.2
- [x] Under water, from the camera's liquid and its depth in the sky object (`UnderwaterMedium` and its three settings)
- [x] **Tested in the game, 30 December 2026:** underwater fog in Elwynn has the calculated thickness and costs 1.3 ms
- [x] **Tested in the game, 30 December 2026:** the user saw nothing wrong as the camera crossed the surface
- [x] Lamps glow in the fog, from the client's own table of lights (`LocalLights` and its settings, Ctrl+F8)
- [x] Lights for the lamps whose models have none, from the map files and a 3.3.5a client's models (`lampdata.bin`)
- [x] **Test:** lamps in Goldshire and its inn: the user saw the glow work, 30 December 2026
- [x] Cut the lamps' cost: from 2 to 4 ms with eight in view to at most about .25
- [x] **Tested in the game, 31 December 2026:** lamps at night, one of them glowing in the rain fog before a tree
- [x] Lights for the lamps that only Cataclysm and Pandaria have, from the look of their models
- [ ] **Test:** those lamps on the Wandering Isle, in Gilneas and by night on Pandaria's mainland
- [x] Light shafts from the sun and moon (`GodRays`, Ctrl+F7), with the own character kept apart
- [x] Colour grading of the 3D view between the glow and the interface (`ColorGrading`, `World` settings, Ctrl+F6)
- [x] **Tested in the game, 30 December 2026:** grading in Elwynn, the interface keeps its colours; some frames flickered
- [x] **Tested in the game, 30 December 2026:** no flicker with the topology hook, 0 of 14,400 frames missed
- [x] Cut the storm fog's cost a second time: fewer steps near by, none behind solid fog
- [x] **Tested in the game, 30 December 2026:** the storm fog takes 3.5 to 3.8 ms, down from 5.1 to 5.3
- [x] The shafts fade with the storm, as the client's own sun and moon do
- [x] **Tested in the game, 30 December 2026:** no shafts in full rain; the cost stayed at 3.5 to 3.9 ms
- [x] Open `Data\patch-N.mpq` for darker nights (`DarkerNights`)
- [x] **Tested in the game, 31 December 2026:** the darker nights load, and the rain fog shows at night
- [x] **Tested in the game, 31 December 2026:** the user found the darkness and a clear night right
- [ ] **Test:** the cost of fog and grading with no other game on the graphics card
- [x] **Test:** the moon's shafts in Elwynn, and the character in front of the sun
- [x] Things in front of the sun and moon hide their glow (`LightShadow`, Ctrl+F5)
- [x] **Tested in the game, 30 December 2026:** that shadow by the sun, on the Wandering Isle; cost lost in the noise
- [x] **Tested in the game, 30 December 2026:** that shadow by the moon before Stormwind's gate, and the moon's brightness
      with `MoonScatter=0.35`, which the user found right
- [x] **Test:** no round shadow under the character while the shafts are drawn
- [x] **Test:** the sun's glow and shafts stay while the camera turns under an open sky
- [x] Fog for Cataclysm's and Pandaria's maps and zones, from the 5.4.8 client's own light tables
      (`tools/mop/convert_new_lights.py`, `CataclysmDensity`, `PandariaDensity` and their sky and lamp settings)
- [x] **Test:** thickness in Gilneas City (.7), the Wandering Isle (1) and Kezan (1.4)
- [x] The new zones' fog dims with the darker nights (`--nights`)
- [x] **Tested in the game, 31 December 2026:** Gilneas City by night, with its own thinner fog and its street lamps
- [ ] **Test:** the thinner storm fog of Gilneas City
- [x] The new zones' water has a fog of its own, not that of the air
- [ ] **Test:** diving in Pandaria, the Wandering Isle or Vashj'ir
- [ ] **Test:** thickness in the Lost Isles and on Pandaria's mainland
- [ ] Rewrite `vf_march`, `vf_integrate`, `vf_temporal` and `vf_composite` for `ps_5_0`
- [ ] **Test:** distance haze and ground mist in Elwynn and in the Jade Forest, day and night

### Water surface

- [x] The client's water draws and the inputs of its shaders found in the program file
- [x] The water recognised by its shader, with a test view on Ctrl+F12 and a survey in the log
- [x] **Test:** the test view covers all water and nothing else, and its bands follow the shore (Kezan)
- [x] The fog ends at the water's surface, whose depth the client does not write
- [x] **Test:** the far sea off Kezan is no longer black, and no rig shows through it
- [x] Colour and clearness by depth, from Forever's water types
- [x] **Tested in the game, 31 December 2026:** our water against the client's with Ctrl+F12 in Crystal Lake by day
- [ ] **Test:** the same in a sea, a swamp and a canal, and by night
- [x] Simulated waves, light glint and reflections from them
- [x] **Tested in the game, 31 December 2026:** the waves and the glint on a river of the Wandering Isle, .4 ms
- [x] The zone's own water colour on every map (`WaterZoneColors`)
- [x] **Tested in the game, 31 December 2026:** the river of the Wandering Isle is green again
- [x] **Tested in the game, 31 December 2026:** the zone's colour in Crystal Lake by day
- [ ] **Test:** the same in the Stormwind canals, and the waves at sea
- [x] Foam at the shore, over shallow ground and on the wave crests (`WaterFoam`, `WaterRiverFoam`)
- [x] **Tested in the game, 31 December 2026:** the foam on Kezan's sea shore; a lake's edge was too hard
- [x] **Tested in the game, 31 December 2026:** the softer edge of a lake (`WaterShoreSoftness`)
- [x] The rivers' flow and the foam of their rapids (`WaterFlow`)
- [x] **Tested in the game, 31 December 2026:** the river north of Crystal Lake flows and foams
- [x] Wakes and rings of units as in 3.3.5a, inside the client's own ripple simulation (`WaterRipples`)
- [x] **Tested in the game, 31 December 2026:** stronger rings of rain on the water (`WaterRainRings`)
- [x] The light bends into the water, so a low sun no longer whitens it from inside
- [x] The surface from below as in 3.3.5a, a mirror of the water's own light
- [x] **Tested in the game, 31 December 2026:** a dive in Crystal Lake at 17:51 in the rain, and the surface from below
- [ ] **Test:** the same dive in clear weather with a low sun
- [x] The client's blur under water left out, as in 3.3.5a (`UnderwaterBlur`)
- [x] **Tested in the game, 2 January 2027:** a dive in Crystal Lake with the blur on and off in the panel
- [ ] **Test:** standing, walking, running, swimming and jumping in Crystal Lake, and drops of rain
- [x] Water types of the zones added since Cataclysm (`convert_new_waters.py`)
- [x] **Tested in the game, 31 December 2026:** a pool of the Wandering Isle; the rivers there were still
- [ ] **Test:** a lake and a river in the Jade Forest or Hyjal
- [x] Flow of the rivers in the zones added since Cataclysm (`build_river_flow.py`)
- [x] **Tested in the game, 31 December 2026:** the river at Wu-Song Village on the Wandering Isle flows

### Grass

- [x] The client's grass shaders found, and its own weak wind
- [x] The 3.3.5a build's wind and the parting around the character (`GrassWind`, `GrassWindStrength`, `GrassParting`)
- [x] **Tested in the game, 31 December 2026:** the grass near Goldshire sways and parts, Ctrl+F4 switches it

### Cost of the fog

- [x] The march and the lamps at half width and height, fitted to the full picture (`FogHalfSize`, Ctrl+F3)
- [x] The parts' own times in the log
- [x] **Measured in the game, 31 December 2026:** rain near Goldshire 3.5 to 1.7 ms, Gilneas City 2.2 to 1.0 ms
- [x] **Seen in the game, 31 December 2026:** the owner saw no difference, no outlines and no flicker

### Settings panel

- [x] A window over the game with every setting, changed live and saved to the ini file (`Overlay`, Insert)
- [x] The factors of each zone (`Luxvelum-zones.ini`)
- [x] **Tested in the game, 31 December 2026:** it opens and closes, and `Density` and `Haze` change live
- [x] **Tested in the game, 1 January 2027:** `Haze` and a zone's density are written to the two files
- [x] **Tested by the owner, 1 January 2027:** saving works
- [ ] **Test:** the waves and the wind changed live

### Fog of Azshara and the Barrens

- [x] The client's own outlines and lights for them, and the Barrens' factors for the Southern Barrens
- [ ] **Test:** both zones in the game, in clear weather and in a storm

### Fog of four more old zones

- [x] Western Plaguelands, Silverpine, Dustwallow and Thousand Needles, from the client's outlines and lights
- [ ] **Test:** each of them in the game, in clear weather and in a storm

### Sun at the Singing Pools

- [x] Weaker sun in the fog of the four lights there
- [x] **Tested in the game, 1 January 2027:** right, after a second step that dims the fog's colour as well

### Flames, spells and other see-through models

- [x] The fog drawn before them, and fog for their own distance (`TransparentFog`, Ctrl+F2)
- [x] **Tested in the game, 1 January 2027:** lanterns near and far and rain, near Goldshire at night
- [x] **Tested in the game, 2 January 2027:** 43 minutes from Stormwind to Redridge; the owner approved it

## Known risks

- **Anti-cheat.** `Scan.dll`, `Scan-64.dll` and `Warden` ship with this client, and the port patches a global in
  the client's memory and hooks a vtable. `rebuffed.dll` already does the same, so injection as such is tolerated,
  but the owner should confirm with the realm before any public build.
- **The D3D11 renderer is less hookable than D3D9 was.** Deferred contexts, state objects and the client's own
  render-target management mean a pass of ours must save and restore more state than `ps_3_0` ever did.
- **`rebuffed.dll` patches the client at run time.** Its patches are logged by RVA in `Logs\rebuffed.log`; any
  address this port takes must be checked against that list before it is trusted.
- **Data.** The fog and water kits were built for the old world. Pandaria and Cataclysm's zones have fog
  derived from the client's lights, not authored for them; so have Azshara, the Barrens, the Western Plaguelands,
  Silverpine, Dustwallow and Thousand Needles. The rest of Eastern Kingdoms and Kalimdor keeps Classic's. Under water the new zones have fog as well. The
  rivers' flow in the new zones is calculated from their water, not authored.

## Toolchain

| | |
|---|---|
| Compiler | MSVC 14.51 (`VC\Tools\MSVC\14.51.36231`), x64 host and target |
| Shaders | `fxc.exe` from the Windows 10 SDK 10.0.26100.0 |
| Python | 3.14.6, with `capstone` 5.0.7 and `pefile` 2024.8.26 |
| CMake | 4.5.2 |
| Generator | `NMake Makefiles` under `vcvarsall.bat x64` — the BuildTools instance is not registered, so CMake's Visual Studio generator does not find it |
| Configure | `cmake -S mop -B build-mop -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release` |
| Build | `cmake --build build-mop` → `Luxvelum64.dll` and `version.dll` |
