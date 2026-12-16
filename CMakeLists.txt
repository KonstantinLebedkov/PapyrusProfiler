cmake_minimum_required(VERSION 3.21)
message("Using toolchain file ${CMAKE_TOOLCHAIN_FILE}.")

########################################################################################################################
## Define project
########################################################################################################################
project(
        PapyrusProfiler
        VERSION 2.5.2
        DESCRIPTION "A profiler for Skyrim's Papyrus scripting language."
        LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)

set(PROJECT_FRIENDLY_NAME "Papyrus Profiler")
include(GNUInstallDirs)

configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.rc.in
        ${CMAKE_CURRENT_BINARY_DIR}/version.rc
        @ONLY)

configure_file(
        ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.h.in
        ${CMAKE_CURRENT_SOURCE_DIR}/include/version.h
        @ONLY)

set(sources
        src/Settings.cpp
        src/ProfilingConfig.cpp
        src/ProfilingHook.cpp
        src/Papyrus.cpp
        src/Main.cpp

        ${CMAKE_CURRENT_BINARY_DIR}/version.rc)


#########################################################################################################################
### Build options
#########################################################################################################################
message("Options:")

########################################################################################################################
## Configure target DLL
########################################################################################################################
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(COMMONLIB_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/external/CommonLibSSE-NG/extern/CommonLibSSE" CACHE PATH "CommonLibSSE-NG source")
add_subdirectory("${COMMONLIB_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}/CommonLibSSE")
include("${COMMONLIB_SOURCE}/cmake/CommonLibSSE.cmake")


find_path(RAPIDXML_INCLUDE_DIRS "rapidxml/rapidxml.hpp")
find_package(yaml-cpp CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_path(SIMPLEINI_INCLUDE_DIRS "SimpleIni.h")

add_library(${PROJECT_NAME} SHARED ${sources})
target_link_libraries(${PROJECT_NAME} PRIVATE CommonLibSSE::CommonLibSSE)
add_library("${PROJECT_NAME}::${PROJECT_NAME}" ALIAS "${PROJECT_NAME}")

target_include_directories(${PROJECT_NAME}
        PRIVATE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
        $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/src>
        $<INSTALL_INTERFACE:src>
        ${RAPIDXML_INCLUDE_DIRS}
        ${SIMPLEINI_INCLUDE_DIRS})

target_include_directories(${PROJECT_NAME}
        PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_link_libraries(${PROJECT_NAME}
        PRIVATE
        nlohmann_json::nlohmann_json
        yaml-cpp::yaml-cpp)

target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /bigobj)
target_precompile_headers(${PROJECT_NAME}
        PRIVATE
        src/PCH.h)
