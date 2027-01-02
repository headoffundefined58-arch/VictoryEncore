cmake_minimum_required(VERSION 3.21)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

project(VictoryEncore LANGUAGES CXX VERSION 1.0.0)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /utf-8 /EHsc /permissive-")

set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /Zi /FS")
set(CMAKE_SHARED_LINKER_FLAGS_RELEASE "${CMAKE_SHARED_LINKER_FLAGS_RELEASE} /DEBUG:FULL")

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SKSE_SUPPORT_XBYAK OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)

add_subdirectory("external/CommonLibSSE-NG" CommonLibSSE)

set(SOURCES
    src/main.cpp
    src/Platform.cpp
    src/Settings.cpp
    src/DancePlayback.cpp
    src/VEDanceTokenCondition.cpp
    src/OARConditionTypes.cpp
    src/GoroshiCatalog.cpp
    src/GoroshiAudio.cpp
    src/LDACatalog.cpp
    src/LDAAudio.cpp
    src/LDAFacial.cpp
    src/LDAAnimationClock.cpp
    src/LDACamera.cpp
    src/ParticipantGuard.cpp
    src/HUDGate.cpp
    src/SessionInputGate.cpp
    src/MusicAnalyzer.cpp
    src/MusicCatalog.cpp
    src/I18n.cpp
    src/SMFMenu.cpp
	src/Showcase.cpp
	src/MainPump.cpp
	src/Hooks.cpp
	src/ScreenReplay.cpp
)

add_library(${PROJECT_NAME} SHARED ${SOURCES})
target_include_directories(${PROJECT_NAME} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/external")
target_link_libraries(${PROJECT_NAME} PRIVATE CommonLibSSE::CommonLibSSE d3d11 dxgi d3dcompiler)
target_precompile_headers(${PROJECT_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/PCH.h")

set_target_properties(${PROJECT_NAME} PROPERTIES
    OUTPUT_NAME "${PROJECT_NAME}"
    PREFIX ""
)
