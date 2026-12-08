# d3dx_native: Wine D3DX9 effect framework (d3dx9_26 flavour) as a native C library.
#
# Usage from the app CMakeLists.txt (not wired in yet):
#   set(DXVK_NATIVE_INCLUDE_DIR <dxvk-source>/include/native)   # the headers DXVK was built with
#   include(${CMAKE_CURRENT_SOURCE_DIR}/d3dx_native/d3dx_native.cmake)
#   target_link_libraries(<app> PRIVATE d3dx_native)
#
# Verified command line (NDK 28.2.13676358, one file at a time):
#   clang --target=aarch64-linux-android29 -std=gnu11 -O2 -fPIC -c <file>.c
#         -DD3DX_NATIVE=1 -DD3DX_SDK_VERSION=26
#         -I d3dx_native/compat -I d3dx_native/include -I d3dx_native
#         -I <dxvk>/include/native/windows -I <dxvk>/include/native/directx
#         -Wno-unused-function -Wno-missing-declarations

if(NOT DEFINED DXVK_NATIVE_INCLUDE_DIR)
    message(FATAL_ERROR "d3dx_native: set DXVK_NATIVE_INCLUDE_DIR to <dxvk-source>/include/native")
endif()

set(D3DX_NATIVE_DIR ${CMAKE_CURRENT_LIST_DIR})

add_library(d3dx_native STATIC
    ${D3DX_NATIVE_DIR}/effect.c
    ${D3DX_NATIVE_DIR}/preshader.c
    ${D3DX_NATIVE_DIR}/shader_ctab.c
    ${D3DX_NATIVE_DIR}/d3dx_native_stubs.c
)

set_target_properties(d3dx_native PROPERTIES
    C_STANDARD 11
    C_EXTENSIONS ON
    POSITION_INDEPENDENT_CODE ON
)

target_compile_definitions(d3dx_native PRIVATE D3DX_NATIVE=1 D3DX_SDK_VERSION=26)

# Order matters: compat/ must win over the DXVK and Wine headers
# (it provides wine/debug.h, windef.h, wingdi.h, winternl.h, d3dcompiler.h).
target_include_directories(d3dx_native PRIVATE
    ${D3DX_NATIVE_DIR}/compat
    ${D3DX_NATIVE_DIR}/include
    ${D3DX_NATIVE_DIR}
    ${DXVK_NATIVE_INCLUDE_DIR}/windows
    ${DXVK_NATIVE_INCLUDE_DIR}/directx
)

# -O2 as verified above: the debug build type gives no -O at all, and at -O0 the effects took 29% of the
# render thread in a Most Wanted race (simpleperf, Galaxy Z Fold7, December 2026).
target_compile_options(d3dx_native PRIVATE -O2 -Wno-unused-function -Wno-missing-declarations)

target_link_libraries(d3dx_native PRIVATE m)
