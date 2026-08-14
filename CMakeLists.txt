cmake_minimum_required(VERSION 3.16)
project(live-png VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# --- nlohmann/json (header-only, has CMake target) ---
FetchContent_Declare(json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(json)

# --- stb (header-only, no CMake target) ---
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(stb)

# --- tinyosc (pure C, no CMake target) ---
FetchContent_Declare(tinyosc
    GIT_REPOSITORY https://github.com/mhroth/tinyosc.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(tinyosc)
add_library(tinyosc STATIC ${tinyosc_SOURCE_DIR}/tinyosc.c)
target_include_directories(tinyosc PUBLIC ${tinyosc_SOURCE_DIR})
if(WIN32)
    target_link_libraries(tinyosc PUBLIC ws2_32)
endif()

# --- psd_sdk (C/C++, has its own CMake build but we create our own target) ---
FetchContent_Declare(psd_sdk
    GIT_REPOSITORY https://github.com/MolecularMatters/psd_sdk.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
# Use Populate instead of MakeAvailable to avoid building the SDK's own targets
FetchContent_GetProperties(psd_sdk)
if(NOT psd_sdk_POPULATED)
    FetchContent_Populate(psd_sdk)
endif()

# psd_sdk needs platform porting — start with Linux/POSIX.
# We build our own target from its sources to control compilation flags.
# Include everything *except* the platform-specific NativeFile implementations
# (they are mutually exclusive per platform).
file(GLOB_RECURSE PSD_SDK_SOURCES
    ${psd_sdk_SOURCE_DIR}/src/Psd/*.cpp
    ${psd_sdk_SOURCE_DIR}/src/Psd/*.c
)

# Exclude platform-specific source files that don't match the current platform.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(REMOVE_ITEM PSD_SDK_SOURCES
        ${psd_sdk_SOURCE_DIR}/src/Psd/PsdNativeFile.cpp
        ${psd_sdk_SOURCE_DIR}/src/Psd/PsdNativeFile_Mac.mm
    )
elseif(WIN32)
    list(REMOVE_ITEM PSD_SDK_SOURCES
        ${psd_sdk_SOURCE_DIR}/src/Psd/PsdNativeFile_Linux.cpp
        ${psd_sdk_SOURCE_DIR}/src/Psd/PsdNativeFile_Mac.mm
    )
elseif(APPLE)
    list(REMOVE_ITEM PSD_SDK_SOURCES
        ${psd_sdk_SOURCE_DIR}/src/Psd/PsdNativeFile.cpp
        ${psd_sdk_SOURCE_DIR}/src/Psd/PsdNativeFile_Linux.cpp
    )
endif()

add_library(psd_sdk STATIC ${PSD_SDK_SOURCES})
target_include_directories(psd_sdk PUBLIC ${psd_sdk_SOURCE_DIR}/src)

# The SDK's .c files use static_assert (C++ keyword, C11 macro from <assert.h>).
# Compile them as C++ to avoid the macro requirement in C.
set_source_files_properties(
    ${psd_sdk_SOURCE_DIR}/src/Psd/Psdminiz.c
    PROPERTIES LANGUAGE CXX
)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(psd_sdk PRIVATE PSD_PLATFORM_LINUX=1)
elseif(WIN32)
    target_compile_definitions(psd_sdk PRIVATE PSD_PLATFORM_WINDOWS=1)
elseif(APPLE)
    target_compile_definitions(psd_sdk PRIVATE PSD_PLATFORM_MAC=1)
endif()

# --- SDL3 (system) ---
find_package(SDL3 REQUIRED)

# --- Libraries ---
add_library(livepng_common STATIC
    src/common/config_loader.cpp
    src/common/logger.cpp
    src/common/stb_impl.cpp
)
target_link_libraries(livepng_common PUBLIC nlohmann_json::nlohmann_json)
target_include_directories(livepng_common PUBLIC ${stb_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src)

add_library(livepng_init STATIC
    src/init/init_command.cpp
    src/init/psd_extractor.cpp
    src/init/asset_processor.cpp
    src/init/config_builder.cpp
)
target_link_libraries(livepng_init PUBLIC livepng_common psd_sdk)

add_library(livepng_run STATIC
    src/run/run_command.cpp
    src/run/osc_receiver.cpp
    src/run/state_machine.cpp
    src/run/renderer.cpp
)
target_link_libraries(livepng_run PUBLIC livepng_common SDL3::SDL3 tinyosc)
if(WIN32)
    target_link_libraries(livepng_run PRIVATE ws2_32 iphlpapi)
endif()

add_executable(live-png src/main.cpp)
target_link_libraries(live-png PRIVATE livepng_init livepng_run)
if(WIN32)
    target_link_libraries(live-png PRIVATE ws2_32 iphlpapi)
endif()
