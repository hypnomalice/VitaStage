# SPDX-License-Identifier: MIT
add_executable(vstage_05_stress main.cpp)
set_target_properties(vstage_05_stress PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)
target_include_directories(vstage_05_stress PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_options(vstage_05_stress PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(VITA)
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    target_link_libraries(vstage_05_stress PRIVATE VitaStage::VitaStage SceCtrl_stub SceIofilemgr_stub)
    vita_create_self(vstage_05_stress.self vstage_05_stress)
    vita_create_vpk(VitaStage_05_Stress.vpk VSTG00005 vstage_05_stress.self
        VERSION 01.00
        NAME "VitaStage 05 Stress"
    )
else()
    target_link_libraries(vstage_05_stress PRIVATE VitaStage::VitaStage)
endif()
