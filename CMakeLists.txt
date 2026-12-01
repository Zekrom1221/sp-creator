cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(SPCreator VERSION 0.9.0)

add_library(${PROJECT_NAME} SHARED
    src/Convert2081.cpp
    src/Disk.cpp
    src/main.cpp
    src/SPList.cpp
    src/Storage.cpp
    src/StorageList.cpp
    src/Text.cpp
    src/Transfer.cpp
    src/Update.cpp
)

# The smoke test (src/Smoke.inl): development builds only, never a release.
option(SPC_SMOKE "Build the smoke test in" OFF)
if (SPC_SMOKE)
    target_compile_definitions(${PROJECT_NAME} PRIVATE SPC_SMOKE)
    # Eclipse Menu's API headers from the installed mod (its folder in geode/unzipped), for the tests with it.
    if (SPC_ECLIPSE_API AND EXISTS "${SPC_ECLIPSE_API}/include/config.hpp")
        target_include_directories(${PROJECT_NAME} PRIVATE "${SPC_ECLIPSE_API}")
        target_compile_definitions(${PROJECT_NAME} PRIVATE SPC_ECLIPSE_API)
        message(STATUS "Smoke test with Eclipse's API: ${SPC_ECLIPSE_API}")
    endif()
endif()

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

# zlib for the SP files (src/Storage.cpp), built in: the game's own isn't exported.
CPMAddPackage(
    NAME zlib
    GITHUB_REPOSITORY madler/zlib
    GIT_TAG v1.3.2
    OPTIONS "ZLIB_BUILD_TESTING OFF" "ZLIB_BUILD_SHARED OFF" "ZLIB_INSTALL OFF"
)
target_link_libraries(${PROJECT_NAME} ZLIB::ZLIBSTATIC)

setup_geode_mod(${PROJECT_NAME})
