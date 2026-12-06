# NFSU2 Android Builder: one self-contained Windows x64 executable (static CRT, fonts embedded).
#   cmake -S builder -B builder/build -A x64 [-DBUILDER_SOURCE_REPO=<git url>] [-DBUILDER_SOURCE_REF=<commit>]
#   cmake --build builder/build --config Release
cmake_minimum_required(VERSION 3.21)
project(NFSU2AndroidBuilder VERSION 1.0.3 LANGUAGES CXX RC)

set(BUILDER_SOURCE_REPO "https://github.com/gangg111/nfsu2-android.git" CACHE STRING "Git repository of the port")
set(BUILDER_SOURCE_REF "main" CACHE STRING "Commit (or branch) of the port the builder builds")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(nfsu2-android-builder WIN32
    src/main.cpp src/engine.cpp src/engine.h src/text.h res/builder.rc)
target_compile_definitions(nfsu2-android-builder PRIVATE UNICODE _UNICODE
    BUILDER_SOURCE_REPO=L"${BUILDER_SOURCE_REPO}" BUILDER_SOURCE_REF=L"${BUILDER_SOURCE_REF}"
    BUILDER_VERSION=L"${PROJECT_VERSION}")
target_compile_options(nfsu2-android-builder PRIVATE /utf-8 /W4 /permissive-)
target_link_libraries(nfsu2-android-builder PRIVATE d2d1 dwrite windowscodecs winhttp bcrypt shell32 ole32 shlwapi)
set_target_properties(nfsu2-android-builder PROPERTIES OUTPUT_NAME "NFSU2-Android-Builder")
# The manifest comes from res/builder.manifest (DPI awareness, long paths).
target_link_options(nfsu2-android-builder PRIVATE /MANIFEST:NO)
