cmake_minimum_required(VERSION 3.25)
project(model_manager CXX)

# Same Dusklight SDK commit Crests of Courage 1.10.1 is built against. Change it only on purpose:
# a mod built against another SDK commit can refuse to load.
set(DUSK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../dusklight" CACHE PATH "Path to dusk source root")
if (NOT EXISTS "${DUSK_DIR}/sdk/CMakeLists.txt")
    if (NOT DUSKLIGHT_VERSION)
        set(DUSKLIGHT_VERSION "b245c6bef8b4a370afb2453104a585dd41c97676")
    endif ()
    include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/FetchDusklight.cmake")
    set(DUSK_DIR "${DUSKLIGHT_DIR}")
endif ()
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_subdirectory("${DUSK_DIR}/sdk" dusk-sdk EXCLUDE_FROM_ALL)

add_mod(model_manager
    FEATURES game fmt
    SOURCES  src/mod.cpp
             src/skins.cpp
             src/models.cpp
             src/mm_local.cpp
             src/mm_compat.cpp
             src/util.cpp
             src/colors.cpp
    MOD_JSON mod.json
)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/mod.json" MM_MOD_JSON)
string(JSON MM_MOD_VERSION GET "${MM_MOD_JSON}" version)
target_compile_definitions(model_manager PRIVATE MODEL_MANAGER_VERSION="${MM_MOD_VERSION}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mod.json")

if(MSVC)
    target_compile_options(model_manager PRIVATE /Zc:__cplusplus)
endif()
