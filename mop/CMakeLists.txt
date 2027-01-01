cmake_minimum_required(VERSION 3.20)
project(luxvelum_mop CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "the Mists of Pandaria port targets the 64-bit client; configure with -A x64")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

file(GLOB FXC_CANDIDATES "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/bin/10.*/x64/fxc.exe")
if(FXC_CANDIDATES)
    list(SORT FXC_CANDIDATES COMPARE NATURAL ORDER DESCENDING)
    list(GET FXC_CANDIDATES 0 FXC_DEFAULT)
endif()
set(FXC "${FXC_DEFAULT}" CACHE FILEPATH "HLSL compiler (fxc.exe)")
if(NOT EXISTS "${FXC}")
    message(FATAL_ERROR "fxc.exe not found; install the Windows SDK or set -DFXC=<path>")
endif()

set(SHADER_DIR ${REPO_ROOT}/shaders)
set(SHADER_OUT ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT})

set(MOP_SHADER_HEADERS)
function(mop_shader name source profile)
    set(out ${SHADER_OUT}/${name}.h)
    add_custom_command(
        OUTPUT ${out}
        COMMAND "${FXC}" /nologo /O3 /T ${profile} /E main /Vn g_${name} ${ARGN}
                /Fh ${out} ${SHADER_DIR}/${source}
        DEPENDS ${SHADER_DIR}/${source} ${SHADER_DIR}/mp_fog_frame.hlsli ${SHADER_DIR}/mp_fog_noise.hlsli
                ${SHADER_DIR}/mp_fog_lamps.hlsli ${SHADER_DIR}/mp_ray_frame.hlsli
                ${SHADER_DIR}/mp_light_shadow_frame.hlsli ${SHADER_DIR}/mp_ray_character.hlsli
                ${SHADER_DIR}/vf_pixel_noise.hlsli ${SHADER_DIR}/mp_water_client.hlsli
                ${SHADER_DIR}/mp_water_types.hlsli ${SHADER_DIR}/mp_water_foam.hlsli
                ${SHADER_DIR}/mp_water_current.hlsli ${SHADER_DIR}/mp_grass_wind.hlsli
                ${SHADER_DIR}/mp_zone_march.hlsli ${SHADER_DIR}/mp_half_fog.hlsli
                ${SHADER_DIR}/mp_water_rippling.hlsli
        COMMENT "fxc ${name}"
        VERBATIM)
    set(MOP_SHADER_HEADERS ${MOP_SHADER_HEADERS} ${out} PARENT_SCOPE)
endfunction()

mop_shader(mp_fullscreen_vs mp_fullscreen_vs.hlsl vs_5_0)
mop_shader(mp_stage_one mp_stage_one.hlsl ps_5_0)
mop_shader(mp_world_fog mp_world_fog.hlsl ps_5_0)
foreach(variant RANGE 0 7)
    math(EXPR lamps "${variant} & 1")
    math(EXPR shafts "(${variant} >> 1) & 1")
    math(EXPR half "(${variant} >> 2) & 1")
    mop_shader(mp_zone_fog_${variant} mp_zone_fog.hlsl ps_5_0 /DLAMPS=${lamps} /DSHAFTS=${shafts} /DHALF=${half})
endforeach()
mop_shader(mp_zone_fog_half mp_zone_fog_half.hlsl ps_5_0 /DLAMPS=0)
mop_shader(mp_zone_fog_half_lamps mp_zone_fog_half.hlsl ps_5_0 /DLAMPS=1)
mop_shader(mp_light_shadow mp_light_shadow.hlsl ps_5_0)
mop_shader(mp_light_shadow_blur mp_light_shadow_blur.hlsl ps_5_0 /DFIRST_OFFSET=-1.5)
mop_shader(mp_light_shadow_centre mp_light_shadow_blur.hlsl ps_5_0 /DFIRST_OFFSET=-0.5)
mop_shader(mp_ray_mask mp_ray_mask.hlsl ps_5_0)
mop_shader(mp_ray_blur mp_ray_blur.hlsl ps_5_0)
mop_shader(mp_ray_shafts mp_ray_shafts.hlsl ps_5_0)
mop_shader(mp_world_grade mp_world_grade.hlsl ps_5_0)
mop_shader(mp_world_grid mp_world_grid.hlsl ps_5_0)
mop_shader(mp_water_depth mp_water_depth.hlsl ps_5_0)
mop_shader(mp_water_surface_full mp_water_surface.hlsl ps_5_0 /DRIPPLED /DCOARSE=1 /DMIRROR=1)
mop_shader(mp_water_surface_coarse mp_water_surface.hlsl ps_5_0 /DRIPPLED /DCOARSE=1 /DMIRROR=0)
mop_shader(mp_water_surface_mirror mp_water_surface.hlsl ps_5_0 /DRIPPLED /DCOARSE=0 /DMIRROR=1)
mop_shader(mp_water_underside mp_water_underside.hlsl ps_5_0 /DRIPPLED)
mop_shader(mp_water_waves_rows mp_water_waves.hlsl cs_5_0 /DSTAGE=0)
mop_shader(mp_water_waves_columns mp_water_waves.hlsl cs_5_0 /DSTAGE=1)
mop_shader(mp_water_waves_maps mp_water_waves.hlsl cs_5_0 /DSTAGE=2)
mop_shader(mp_ripple_step mp_ripple_step.hlsl ps_5_0)
mop_shader(mp_ripple_none mp_ripple_none.hlsl ps_5_0)
mop_shader(mp_ripple_drops mp_ripple_drops.hlsl ps_5_0)
mop_shader(mp_water_test_above mp_water_test.hlsl ps_5_0 /DKIND=0)
mop_shader(mp_water_test_below mp_water_test.hlsl ps_5_0 /DKIND=1)
mop_shader(mp_water_test_fog mp_water_test.hlsl ps_5_0 /DKIND=2)
foreach(variant RANGE 0 15)
    math(EXPR instanced "${variant} & 1")
    math(EXPR see_through "(${variant} >> 1) & 1")
    math(EXPR shadowed "(${variant} >> 2) & 1")
    math(EXPR lamps "(${variant} >> 3) & 1")
    mop_shader(mp_grass_${variant} mp_grass.hlsl vs_5_0 /DPREPASS=0 /DINSTANCED=${instanced}
               /DSEE_THROUGH=${see_through} /DSHADOWED=${shadowed} /DLAMPS=${lamps})
endforeach()
foreach(variant RANGE 0 3)
    math(EXPR instanced "${variant} & 1")
    math(EXPR see_through "(${variant} >> 1) & 1")
    mop_shader(mp_grass_depth_${variant} mp_grass.hlsl vs_5_0 /DPREPASS=1 /DINSTANCED=${instanced}
               /DSEE_THROUGH=${see_through} /DSHADOWED=0 /DLAMPS=0)
endforeach()
mop_shader(mp_depth_view mp_depth_view.hlsl ps_5_0 /DDEPTH_SAMPLES=1)
mop_shader(mp_depth_view_ms mp_depth_view.hlsl ps_5_0 /DDEPTH_SAMPLES=8)

add_custom_target(mop_shaders DEPENDS ${MOP_SHADER_HEADERS})

include(FetchContent)
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.92.9b.tar.gz
    URL_HASH SHA256=21d8a0a565e85dce943e375db00812c2f3f0ab21f3f0f7964e364a63422d7f99)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui
    PUBLIC IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS
    PRIVATE IMGUI_IMPL_WIN32_DISABLE_GAMEPAD IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS
            IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS WIN32_LEAN_AND_MEAN NOMINMAX)

add_library(Luxvelum64 SHARED
    ${REPO_ROOT}/src/mop/mop_dllmain.cpp
    ${REPO_ROOT}/src/mop/client_image_18414.cpp
    ${REPO_ROOT}/src/mop/d3d11_entry.cpp
    ${REPO_ROOT}/src/mop/dxgi_capture.cpp
    ${REPO_ROOT}/src/mop/stage_one_pass.cpp
    ${REPO_ROOT}/src/mop/depth_access.cpp
    ${REPO_ROOT}/src/mop/depth_selection.cpp
    ${REPO_ROOT}/src/mop/depth_view_pass.cpp
    ${REPO_ROOT}/src/mop/pipeline_state.cpp
    ${REPO_ROOT}/src/mop/matrix_shapes.cpp
    ${REPO_ROOT}/src/mop/constant_scan.cpp
    ${REPO_ROOT}/src/mop/frame_inputs.cpp
    ${REPO_ROOT}/src/mop/world_grid_pass.cpp
    ${REPO_ROOT}/src/mop/world_fog_pass.cpp
    ${REPO_ROOT}/src/mop/half_fog.cpp
    ${REPO_ROOT}/src/mop/ground_level.cpp
    ${REPO_ROOT}/src/mop/scene_copy.cpp
    ${REPO_ROOT}/src/mop/scene_texture.cpp
    ${REPO_ROOT}/src/mop/interface_start.cpp
    ${REPO_ROOT}/src/mop/world_grade.cpp
    ${REPO_ROOT}/src/mop/world_state.cpp
    ${REPO_ROOT}/src/mop/world_lamps.cpp
    ${REPO_ROOT}/src/mop/lamp_data.cpp
    ${REPO_ROOT}/src/mop/lamp_table.cpp
    ${REPO_ROOT}/src/mop/light_archive.cpp
    ${REPO_ROOT}/src/mop/zone_fog.cpp
    ${REPO_ROOT}/src/mop/client_shaders.cpp
    ${REPO_ROOT}/src/mop/client_effects.cpp
    ${REPO_ROOT}/src/mop/effect_line.cpp
    ${REPO_ROOT}/src/mop/effect_fog.cpp
    ${REPO_ROOT}/src/mop/water_surface.cpp
    ${REPO_ROOT}/src/mop/grass_sway.cpp
    ${REPO_ROOT}/src/mop/water_survey.cpp
    ${REPO_ROOT}/src/mop/water_look.cpp
    ${REPO_ROOT}/src/mop/ripple_step.cpp
    ${REPO_ROOT}/src/mop/water_waves.cpp
    ${REPO_ROOT}/src/mop/water_foam.cpp
    ${REPO_ROOT}/src/mop/water_current.cpp
    ${REPO_ROOT}/src/water_flow.cpp
    ${REPO_ROOT}/src/water_spectrum.cpp
    ${REPO_ROOT}/src/water_data.cpp
    ${REPO_ROOT}/src/water_regions.cpp
    ${REPO_ROOT}/src/mop/water_depth.cpp
    ${REPO_ROOT}/src/mop/sun_shafts.cpp
    ${REPO_ROOT}/src/mop/underwater_blur.cpp
    ${REPO_ROOT}/src/mop/light_shadow.cpp
    ${REPO_ROOT}/src/mop/pass_timer.cpp
    ${REPO_ROOT}/src/mop/settings.cpp
    ${REPO_ROOT}/src/mop/live_panel.cpp
    ${REPO_ROOT}/src/mop/panel_host.cpp
    ${REPO_ROOT}/src/mop/input_watch.cpp
    ${REPO_ROOT}/src/mop/noise_textures.cpp
    ${REPO_ROOT}/src/engine_lights.cpp
    ${REPO_ROOT}/src/local_light_stabiliser.cpp
    ${REPO_ROOT}/src/fog_data.cpp
    ${REPO_ROOT}/src/zone_halo.cpp
    ${REPO_ROOT}/src/world_image.cpp
    ${REPO_ROOT}/src/noise_volume.cpp
    ${REPO_ROOT}/src/log.cpp
    ${REPO_ROOT}/src/install_paths.cpp)

add_dependencies(Luxvelum64 mop_shaders)
target_include_directories(Luxvelum64 PRIVATE ${REPO_ROOT}/src ${CMAKE_CURRENT_BINARY_DIR})
target_compile_definitions(Luxvelum64 PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(Luxvelum64 PRIVATE d3d11 dxgi imgui)

add_library(version SHARED
    ${REPO_ROOT}/proxy/version_proxy_x64.cpp
    ${REPO_ROOT}/proxy/version_x64.def)

target_link_libraries(version PRIVATE Luxvelum64)
target_compile_definitions(version PRIVATE WIN32_LEAN_AND_MEAN)
set_target_properties(version PROPERTIES OUTPUT_NAME version PREFIX "")
