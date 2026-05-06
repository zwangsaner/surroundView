cmake_minimum_required(VERSION 3.14)
project(mdc_roundview_stitcher LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MDC_STITCH_BUILD_APP "Build the raw-file roundview stitching executable" ON)
option(MDC_STITCH_BUILD_EXAMPLES "Build standalone examples" ON)
set(MDC_STITCH_TOMLPLUSPLUS_VENDOR_DIR
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus"
    CACHE PATH
    "Path to a vendored tomlplusplus checkout containing include/toml++/toml.hpp")

if(NOT DEFINED ASCEND_TOOLKIT_HOME)
    if(DEFINED ENV{ASCEND_TOOLKIT_HOME})
        set(ASCEND_TOOLKIT_HOME "$ENV{ASCEND_TOOLKIT_HOME}")
    elseif(EXISTS "/usr/local/Ascend/ascend-toolkit/latest")
        set(ASCEND_TOOLKIT_HOME "/usr/local/Ascend/ascend-toolkit/latest")
    else()
        message(FATAL_ERROR "ASCEND_TOOLKIT_HOME is not set and the default Ascend toolkit path was not found")
    endif()
endif()

find_path(ASCEND_INCLUDE_DIR
    NAMES acl/acl.h acl/dvpp/hi_dvpp.h
    PATHS "${ASCEND_TOOLKIT_HOME}/include"
    NO_DEFAULT_PATH)

find_library(ASCENDCL_LIB
    NAMES ascendcl
    PATHS "${ASCEND_TOOLKIT_HOME}/lib64" "${ASCEND_TOOLKIT_HOME}/lib"
    NO_DEFAULT_PATH)

find_library(ACL_DVPP_MPI_LIB
    NAMES acl_dvpp_mpi
    PATHS "${ASCEND_TOOLKIT_HOME}/lib64" "${ASCEND_TOOLKIT_HOME}/lib"
    NO_DEFAULT_PATH)

if(NOT ASCEND_INCLUDE_DIR OR NOT ASCENDCL_LIB OR NOT ACL_DVPP_MPI_LIB)
    message(FATAL_ERROR "CANN headers or libraries were not found under ${ASCEND_TOOLKIT_HOME}")
endif()

find_package(tomlplusplus CONFIG QUIET)
if(TARGET tomlplusplus::tomlplusplus)
    set(MDC_STITCH_TOMLPLUSPLUS_TARGET tomlplusplus::tomlplusplus)
elseif(EXISTS "${MDC_STITCH_TOMLPLUSPLUS_VENDOR_DIR}/include/toml++/toml.hpp")
    add_library(tomlplusplus_vendor INTERFACE)
    target_include_directories(tomlplusplus_vendor
        INTERFACE "${MDC_STITCH_TOMLPLUSPLUS_VENDOR_DIR}/include")
    add_library(tomlplusplus::tomlplusplus ALIAS tomlplusplus_vendor)
    set(MDC_STITCH_TOMLPLUSPLUS_TARGET tomlplusplus::tomlplusplus)
else()
    message(FATAL_ERROR
        "tomlplusplus was not found. Install a CMake package that exports "
        "tomlplusplus::tomlplusplus, or vendor tomlplusplus under "
        "${MDC_STITCH_TOMLPLUSPLUS_VENDOR_DIR}/include/toml++/toml.hpp")
endif()

add_library(mdc_roundview_stitcher
    src/config.cpp
    src/dvpp_runtime.cpp
    src/roundview_stitcher.cpp)

target_include_directories(mdc_roundview_stitcher
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${ASCEND_INCLUDE_DIR}")

target_link_libraries(mdc_roundview_stitcher
    PUBLIC
        "${ASCENDCL_LIB}"
        "${ACL_DVPP_MPI_LIB}"
    PRIVATE
        ${MDC_STITCH_TOMLPLUSPLUS_TARGET})

target_compile_options(mdc_roundview_stitcher PRIVATE -Wall -Wextra -Wpedantic)

if(MDC_STITCH_BUILD_APP)
    add_executable(roundview_stitch src/main.cpp)
    target_link_libraries(roundview_stitch PRIVATE mdc_roundview_stitcher)
endif()

if(MDC_STITCH_BUILD_EXAMPLES)
    add_executable(direct_roundview_mock examples/direct_roundview_mock.cpp)
    target_include_directories(direct_roundview_mock PRIVATE "${ASCEND_INCLUDE_DIR}")
    target_link_libraries(direct_roundview_mock PRIVATE "${ASCENDCL_LIB}" "${ACL_DVPP_MPI_LIB}")
    target_compile_options(direct_roundview_mock PRIVATE -Wall -Wextra -Wpedantic)
endif()
