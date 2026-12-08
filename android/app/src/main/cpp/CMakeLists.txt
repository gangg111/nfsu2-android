cmake_minimum_required(VERSION 3.22)
project(NFSU2AndroidBootstrap C CXX)
if(NOT ANDROID OR NOT (ANDROID_ABI STREQUAL "arm64-v8a" OR ANDROID_ABI STREQUAL "armeabi-v7a"))
    message(FATAL_ERROR "This target requires Android arm64-v8a or armeabi-v7a")
endif()
# libadrenotools (custom Vulkan drivers) exists for arm64 only.
if(ANDROID_ABI STREQUAL "arm64-v8a")
    set(NFS_CUSTOM_DRIVERS ON)
else()
    set(NFS_CUSTOM_DRIVERS OFF)
endif()
add_library(native_app_glue STATIC "${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c")
target_include_directories(native_app_glue PUBLIC "${ANDROID_NDK}/sources/android/native_app_glue")
get_filename_component(NFS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(PCRECOMP "${NFS_ROOT}/../pcrecomp")
set(DXVK_SOURCE "${NFS_ROOT}/build/dxvk-source" CACHE PATH "Prepared DXVK native source")
set(DXVK_ANDROID_STATIC ON CACHE BOOL "Link into application" FORCE)
add_subdirectory("${NFS_ROOT}/ports/dxvk_android" "${CMAKE_CURRENT_BINARY_DIR}/dxvk")
set(GEN_DIR "${NFS_ROOT}/src/recomp/gen")
file(GLOB GEN_SOURCES CONFIGURE_DEPENDS "${GEN_DIR}/recomp_*.c")
if(NOT GEN_SOURCES)
    message(FATAL_ERROR "Generate the local game C first; see the project README")
endif()
# Very large translation units leave one compiler working long after all other
# jobs finish. Split only those units, preserving complete functions and headers.
set(ANDROID_GEN_SOURCES)
foreach(source IN LISTS GEN_SOURCES)
    file(SIZE "${source}" source_bytes)
    if(source_bytes GREATER 67108864)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}" "${NFS_ROOT}/scripts/split_android_sources.py")
        execute_process(COMMAND "${Python3_EXECUTABLE}" "${NFS_ROOT}/scripts/split_android_sources.py"
            "${source}" "${CMAKE_CURRENT_BINARY_DIR}/split_guest"
            RESULT_VARIABLE split_status OUTPUT_VARIABLE split_sources OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT split_status EQUAL 0)
            message(FATAL_ERROR "Failed to split lifted Android source: ${source}")
        endif()
        string(REPLACE "\n" ";" split_sources "${split_sources}")
        list(APPEND ANDROID_GEN_SOURCES ${split_sources})
    else()
        list(APPEND ANDROID_GEN_SOURCES "${source}")
    endif()
endforeach()
# server.dll (EA's LAN game server) lifted from a copy relocated to its guest
# base: scripts/prepare_module.py + run_lift.py --prefix server_. Optional: a
# build without it reports LAN hosting as unavailable instead of failing.
set(SERVER_GEN_DIR "${NFS_ROOT}/src/recomp/gen_server")
file(GLOB SERVER_GEN_SOURCES CONFIGURE_DEPENDS "${SERVER_GEN_DIR}/server_recomp_*.c")
list(APPEND ANDROID_GEN_SOURCES ${SERVER_GEN_SOURCES})
set_property(GLOBAL PROPERTY JOB_POOLS guest_compile=4)
add_library(nfs_guest OBJECT ${ANDROID_GEN_SOURCES})
set_property(TARGET nfs_guest PROPERTY JOB_POOL_COMPILE guest_compile)
target_include_directories(nfs_guest PRIVATE "${PCRECOMP}/runtime/recomp32" "${GEN_DIR}" "${SERVER_GEN_DIR}")
# RECOMP_LOCAL_REGS: guest registers live in locals of each lifted function
# (written back at every call and return) so they stay in ARM64 registers.
# RECOMP_MEM_QUAL=: guest memory accesses are not volatile; -fno-strict-aliasing
# keeps the untyped guest memory correct, and lifted loops still make an opaque
# call per back-edge. -fwrapv: x86 integer arithmetic wraps. Both validated by
# scripts/difftest_real.py --cc clang-o2 --local-regs (same result as MSVC).
# RECOMP_X87_WINDOW: the x87 stack is a sliding window (push/pop move one
# index instead of shifting 16 values). Every unit of the library must agree,
# so nfsu2_android (runtime, overrides, widescreen) defines it too.
target_compile_definitions(nfs_guest PRIVATE RECOMP_STRICT_ICALL RECOMP_LOCAL_REGS RECOMP_X87_WINDOW "RECOMP_MEM_QUAL=")
# Optimize the ARM64 game while avoiding aliasing assumptions in x86 accesses;
# retain unwind tables so unsupported HLE paths can exit to the host cleanly.
target_compile_options(nfs_guest PRIVATE -O2 -w -fwrapv -fno-strict-aliasing -fexceptions -ffp-contract=off
    -include "${CMAKE_CURRENT_SOURCE_DIR}/arm64_guest.h")
# The ~27,700 lifted functions are internal to the library: hidden visibility
# turns their cross-file calls from PLT stubs into direct calls, and ThinLTO
# (as in the MW port) can inline small game functions across the generated
# files, which also removes their guest register save/reload. No debug info:
# it only slows the build of 9M generated lines.
option(NFS_GUEST_LTO "ThinLTO over the lifted game code" ON)
target_compile_options(nfs_guest PRIVATE -g0 -fvisibility=hidden)
# ARMv7: guest data is only as aligned as x86 needed, but the lifted code reads
# floats and doubles through plain pointers, and the compiler would use
# LDRD/STRD/VLDR, which fault on such addresses (SIGBUS BUS_ADRALN). ARM64
# loads tolerate it; on 32-bit assume no alignment for unannotated pointers.
if(ANDROID_ABI STREQUAL "armeabi-v7a")
    target_compile_options(nfs_guest PRIVATE -fmax-type-align=1)
endif()
if(NFS_GUEST_LTO)
    target_compile_options(nfs_guest PRIVATE -flto=thin)
endif()
# Host-divergence detector (diagnostic build, gradle -PnfsHostDivergence=ON, as
# in the MW port): out-of-range float->int conversions are where ARM64 and
# x86 give different results (x86 stores the integer indefinite, ARM64
# saturates or wraps). The sanitizer checks each one; the handlers in
# guest_runtime.cpp count hits per call site and log them, and
# scripts/host_divergence_sites.py maps the sites to game instructions using
# the line tables of the unstripped library.
# -PnfsDiagnostics=ON (builder: "Diagnostics"): server traffic, the account request and touch hit
# tests in the log, and game.log in Download/NFSU2 where the player can send it without adb.
option(NFS_DIAGNOSTICS "Diagnostic logging, game.log in Download/NFSU2" OFF)
option(NFS_HOST_DIVERGENCE "Log out-of-range float->int conversions of the game code" OFF)
if(NFS_HOST_DIVERGENCE)
    target_compile_options(nfs_guest PRIVATE -fsanitize=float-cast-overflow -fsanitize-minimal-runtime -gline-tables-only)
    target_compile_definitions(nfs_guest PRIVATE RECOMP_COUNT_INDEFINITE)
endif()
# Custom Vulkan drivers (Turnip, ...) imported in the launcher, as in the MW/Carbon ports.
# libadrenotools is pinned in third_party/ (BSD-2-Clause); no driver is bundled.
if(NFS_CUSTOM_DRIVERS)
    add_subdirectory("${NFS_ROOT}/third_party/libadrenotools" "${CMAKE_CURRENT_BINARY_DIR}/adrenotools")
endif()
add_library(nfsu2_diagnostics SHARED gpu_probe.cpp vulkan_driver.cpp)
target_link_libraries(nfsu2_diagnostics PRIVATE android log dl)
target_compile_options(nfsu2_diagnostics PRIVATE -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers)
# Native ID3DXEffect: Wine's d3dx9 effect framework (LGPL, d3dx_native/, from the
# MW port), used by d3dx_bridge.inc in place of the translated static D3DX.
set(DXVK_NATIVE_INCLUDE_DIR "${DXVK_SOURCE}/include/native")
include("${CMAKE_CURRENT_SOURCE_DIR}/d3dx_native/d3dx_native.cmake")
# Free-roam multiplayer: the upstream nfsu2-web mod (MIT, roam/UPSTREAM.txt) built as its Windows companion is
# (ROAM_HOST_WIN, roam/roam_host_win.h is the port's). Its own flags: upstream code is not held to -Werror, the
# protocol's floats must match the other builds bit for bit (-ffp-contract=off), and a fault in a game function it
# calls reaches guest_runtime.cpp's guard through its frames (-fexceptions).
add_library(nfs_roam OBJECT roam/roam_core.c roam/roam_game.c roam/roam_android.c)
target_compile_definitions(nfs_roam PRIVATE ROAM_HOST_WIN)
target_compile_options(nfs_roam PRIVATE -O2 -w -std=gnu11 -fexceptions -ffp-contract=off -fno-strict-aliasing)
add_library(nfsu2_android SHARED main.cpp guest_runtime.cpp dualsense_haptics.cpp d3d9_bridge.cpp vulkan_driver.cpp "${NFS_ROOT}/src/runtime/overrides.c" "${NFS_ROOT}/src/runtime/widescreen.c" $<TARGET_OBJECTS:nfs_guest> $<TARGET_OBJECTS:nfs_roam>)
target_include_directories(nfsu2_android SYSTEM PRIVATE "${DXVK_SOURCE}/include/native"
  "${DXVK_SOURCE}/include/native/windows" "${DXVK_SOURCE}/include/native/directx")
target_include_directories(nfsu2_android PRIVATE "${PCRECOMP}/runtime/recomp32" "${PCRECOMP}/runtime/win32hle" "${NFS_ROOT}/src/runtime")
# SPEED2.EXE build the generated code was lifted from (scripts/run_lift.py reads
# the same NFSU2_EXE_BUILD environment variable). Empty = the documented build.
set(NFSU2_EXE_BUILD "$ENV{NFSU2_EXE_BUILD}" CACHE STRING "SPEED2.EXE build of the lifted code (empty or f4bb0d99)")
if(NFSU2_EXE_BUILD STREQUAL "f4bb0d99")
  set(EXE_BUILD_DEFS NFSU2_EXE_F4BB0D99)
elseif(NOT NFSU2_EXE_BUILD STREQUAL "")
  message(FATAL_ERROR "Unknown NFSU2_EXE_BUILD '${NFSU2_EXE_BUILD}': add config/hooks-<build>.txt and its table in src/runtime/widescreen.c")
endif()
target_compile_definitions(nfsu2_android PRIVATE RECOMP_STRICT_ICALL RECOMP_X87_WINDOW ${EXE_BUILD_DEFS})
if(NFS_DIAGNOSTICS)
    target_compile_definitions(nfsu2_android PRIVATE NFS_DIAGNOSTICS)
    target_compile_definitions(d3dx_native PRIVATE NFS_DIAGNOSTICS)   # trace markers in effect.c
endif()
if(NFS_HOST_DIVERGENCE)
    target_compile_definitions(nfsu2_android PRIVATE NFS_HOST_DIVERGENCE)
endif()
if(SERVER_GEN_SOURCES)
    target_compile_definitions(nfsu2_android PRIVATE NFS_SERVER_DLL)
endif()
target_compile_features(nfsu2_android PRIVATE cxx_std_17)
target_compile_definitions(nfsu2_android PRIVATE VK_USE_PLATFORM_ANDROID_KHR)
target_compile_options(nfsu2_android PRIVATE -O2 -fno-strict-aliasing -ffp-contract=off -Wall -Wextra -Werror -Wno-missing-field-initializers)
# Calls inside the library bind directly: every indirect call of the lifted code went through three
# PLT stubs (recomp_lookup_manual/recomp_lookup/recomp_lookup_import, ~34,500 sites; @plt 2.9% of
# the render thread in an MW race on a Galaxy A22).
target_link_options(nfsu2_android PRIVATE "-uANativeActivity_onCreate" "-Wl,-Bsymbolic-functions")
target_link_libraries(nfsu2_android PRIVATE native_app_glue android log vulkan dxvk_android d3dx_native aaudio dl)
# In-game frame generation: Lossless Scaling's LSFG 3.1 (third_party/lsfg-vk, MIT) wrapped around
# DXVK's swap chain by lsfg_bridge.cpp, with the shaders read from the player's own Lossless.dll.
# Its own shared library: volk defines globals named like the Vulkan functions (vkGetInstanceProcAddr
# and the rest), which in libnfsu2_android would take the place of the driver's for DXVK. Only the
# nfsLsfg* functions are exported, and it does not link libvulkan (volk opens it).
set(LSFG_ROOT "${NFS_ROOT}/third_party/lsfg-vk")
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(VOLK_STATIC_DEFINES VK_USE_PLATFORM_ANDROID_KHR CACHE STRING "" FORCE)   # the AHardwareBuffer functions, for framegen too
add_subdirectory("${LSFG_ROOT}/thirdparty/volk" "${CMAKE_CURRENT_BINARY_DIR}/lsfg-volk" EXCLUDE_FROM_ALL)
add_subdirectory("${LSFG_ROOT}/thirdparty/dxbc" "${CMAKE_CURRENT_BINARY_DIR}/lsfg-dxbc" EXCLUDE_FROM_ALL)
add_subdirectory("${LSFG_ROOT}/thirdparty/pe-parse/pe-parser-library" "${CMAKE_CURRENT_BINARY_DIR}/lsfg-pe-parse" EXCLUDE_FROM_ALL)
add_subdirectory("${LSFG_ROOT}/framegen" "${CMAKE_CURRENT_BINARY_DIR}/lsfg-framegen" EXCLUDE_FROM_ALL)
# The debug build type gives these no -O at all; upstream builds them optimised.
target_compile_options(lsfg-vk-framegen PRIVATE -O2)
target_compile_options(dxbc PRIVATE -O2)
target_compile_options(pe-parse PRIVATE -O2)
file(GLOB LSFG_HOST_SOURCES "${LSFG_ROOT}/src/context.cpp" "${LSFG_ROOT}/src/mini/*.cpp" "${LSFG_ROOT}/src/extract/*.cpp" "${LSFG_ROOT}/src/utils/utils.cpp")
add_library(nfs_lsfg SHARED lsfg_bridge.cpp ${LSFG_HOST_SOURCES})
set_target_properties(nfs_lsfg PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_include_directories(nfs_lsfg PRIVATE "${LSFG_ROOT}/include")
target_compile_definitions(nfs_lsfg PRIVATE VK_USE_PLATFORM_ANDROID_KHR)
target_compile_options(nfs_lsfg PRIVATE -O2 -fexceptions -Wno-deprecated-declarations -Wno-unused-template)
target_link_libraries(nfs_lsfg PRIVATE pe-parse dxbc lsfg-vk-framegen android log)
target_link_options(nfs_lsfg PRIVATE "-Wl,--exclude-libs,ALL" "-Wl,-z,max-page-size=16384")
target_link_libraries(nfsu2_android PRIVATE nfs_lsfg)
if(NFS_GUEST_LTO)
    target_link_options(nfsu2_android PRIVATE -flto=thin "-Wl,--thinlto-jobs=4"
        "-Wl,--thinlto-cache-dir=${CMAKE_BINARY_DIR}/thinlto-cache")
endif()
# linkernsbypass has data symbols named like libdl's functions; exporting them breaks
# the system loader when it opens the vendor namespace (MW port note).
# Only adrenotools' archives: excluding ALL would also hide native_app_glue's
# ANativeActivity_onCreate, which NativeActivity looks up by name.
foreach(target nfsu2_android nfsu2_diagnostics)
    target_link_options(${target} PRIVATE "-Wl,--exclude-libs,libadrenotools.a:liblinkernsbypass.a" "-Wl,-z,max-page-size=16384")
endforeach()
if(NFS_CUSTOM_DRIVERS)
    foreach(target nfsu2_android nfsu2_diagnostics)
        target_link_libraries(${target} PRIVATE adrenotools)
        target_compile_definitions(${target} PRIVATE NFS_CUSTOM_DRIVERS)
    endforeach()
    target_link_options(hook_impl PRIVATE "-Wl,--exclude-libs,ALL")
    foreach(target adrenotools main_hook file_redirect_hook gsl_alloc_hook hook_impl)
        target_link_options(${target} PRIVATE "-Wl,-z,max-page-size=16384")
    endforeach()
    # adrenotools opens these from nativeLibraryDir at run time.
    add_dependencies(nfsu2_android main_hook file_redirect_hook gsl_alloc_hook hook_impl)
endif()
