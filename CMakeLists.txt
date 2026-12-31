# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.16)

option(VITASTAGE_HOST_BUILD "Build host-only library with software renderer (no VitaSDK)" OFF)
option(VITASTAGE_BUILD_TESTS "Build unit and host golden-render tests" OFF)
option(VITASTAGE_BUILD_EXAMPLES "Build example programs (PC PNG runners or Vita VPKs)" ON)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{VITASDK} AND NOT VITASTAGE_HOST_BUILD AND NOT VITASTAGE_BUILD_TESTS)
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "VitaSDK toolchain")
endif()

project(VitaStage VERSION 1.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(VITASTAGE_CORE_SOURCES
    src/vstage_math.c
    src/vstage_cadence.c
    src/vstage_post.c
    src/vstage_mesh.c
    src/vstage_record.c
    src/vstage_audit.c
)

if(VITA)
    find_package(VitaGXM REQUIRED)
    find_package(VitaCore REQUIRED)
    find_package(VitaBake REQUIRED)

    add_library(VitaStage STATIC
        ${VITASTAGE_CORE_SOURCES}
        src/vstage_vita.c
    )
    target_compile_options(VitaStage PRIVATE
        -Wall -Wextra -Wpedantic -Wno-unused-parameter
        -mcpu=cortex-a9 -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard
        -fomit-frame-pointer -fno-math-errno -fno-trapping-math
        -ffunction-sections -fdata-sections
    )
    target_link_options(VitaStage INTERFACE -Wl,--gc-sections)
    target_link_libraries(VitaStage PUBLIC
        VitaGXM::VitaGXM
        VitaCore::VitaCore
        VitaBake::VitaBakeRT
        SceDisplay_stub
        SceKernelThreadMgr_stub
        m
    )
    set(VITASTAGE_PC_LIBS "-lVitaGXM -lVitaCore -lVitaBakeRT -lSceDisplay_stub -lSceKernelThreadMgr_stub -lm")
else()
    find_package(Threads REQUIRED)

    add_library(VitaStage STATIC
        ${VITASTAGE_CORE_SOURCES}
        host/vstage_host.c
        host/vstage_png.c
    )
    target_compile_definitions(VitaStage PUBLIC VITASTAGE_HOST_ONLY=1)
    target_compile_definitions(VitaStage PRIVATE _POSIX_C_SOURCE=200809L)
    target_compile_options(VitaStage PRIVATE
        -Wall -Wextra -Wpedantic -Wno-unused-parameter
    )
    target_link_libraries(VitaStage PUBLIC Threads::Threads m)
    set(VITASTAGE_PC_LIBS "-lpthread -lm")
endif()

add_library(VitaStage::VitaStage ALIAS VitaStage)

target_include_directories(VitaStage PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

target_include_directories(VitaStage PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/shaders
)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(TARGETS VitaStage
    EXPORT VitaStageTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

install(DIRECTORY include/vitastage
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

configure_package_config_file(
    cmake/VitaStageConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/VitaStageConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/VitaStage
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/VitaStageConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

configure_file(
    cmake/vitastage.pc.in
    "${CMAKE_CURRENT_BINARY_DIR}/vitastage.pc"
    @ONLY
)

install(EXPORT VitaStageTargets
    FILE VitaStageTargets.cmake
    NAMESPACE VitaStage::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/VitaStage
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/VitaStageConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/VitaStageConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/VitaStage
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/vitastage.pc"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)

if(VITASTAGE_BUILD_EXAMPLES)
    add_subdirectory(examples/01_triangle)
    add_subdirectory(examples/02_cube)
    add_subdirectory(examples/03_materials)
    add_subdirectory(examples/04_effects)
    add_subdirectory(examples/05_stress)
endif()

if(VITASTAGE_BUILD_TESTS AND NOT VITA)
    enable_testing()
    add_executable(test_vitastage_core tests/test_vitastage_core.c)
    target_link_libraries(test_vitastage_core PRIVATE VitaStage)
    add_test(NAME test_vitastage_core COMMAND test_vitastage_core)

    add_executable(test_vitastage_cpp tests/test_vitastage_cpp.cpp)
    target_link_libraries(test_vitastage_cpp PRIVATE VitaStage)
    add_test(NAME test_vitastage_cpp COMMAND test_vitastage_cpp)

    add_executable(test_vitastage_phase23 tests/test_vitastage_phase23.c)
    target_link_libraries(test_vitastage_phase23 PRIVATE VitaStage)
    add_test(NAME test_vitastage_phase23 COMMAND test_vitastage_phase23)

    add_executable(test_vitastage_hardening tests/test_vitastage_hardening.c)
    target_link_libraries(test_vitastage_hardening PRIVATE VitaStage)
    add_test(NAME test_vitastage_hardening COMMAND test_vitastage_hardening)
endif()
