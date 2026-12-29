cmake_minimum_required(VERSION 3.20)
project(luxvelum_mop CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "the Mists of Pandaria port targets the 64-bit client; configure with -A x64")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_library(Luxvelum64 SHARED
    ${REPO_ROOT}/src/mop/mop_dllmain.cpp
    ${REPO_ROOT}/src/mop/client_image_18414.cpp
    ${REPO_ROOT}/src/mop/d3d11_entry.cpp
    ${REPO_ROOT}/src/log.cpp
    ${REPO_ROOT}/src/install_paths.cpp)

target_include_directories(Luxvelum64 PRIVATE ${REPO_ROOT}/src)
target_compile_definitions(Luxvelum64 PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(Luxvelum64 PRIVATE d3d11 dxgi)

add_library(version SHARED
    ${REPO_ROOT}/proxy/version_proxy_x64.cpp
    ${REPO_ROOT}/proxy/version_x64.def)

target_link_libraries(version PRIVATE Luxvelum64)
target_compile_definitions(version PRIVATE WIN32_LEAN_AND_MEAN)
set_target_properties(version PROPERTIES OUTPUT_NAME version PREFIX "")
