# SPDX-License-Identifier: MIT
add_executable(vstage_03_materials main.cpp)
set_target_properties(vstage_03_materials PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)
target_include_directories(vstage_03_materials PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_options(vstage_03_materials PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(VITA)
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    target_link_libraries(vstage_03_materials PRIVATE VitaStage::VitaStage SceCtrl_stub)
    vita_create_self(vstage_03_materials.self vstage_03_materials)
    vita_create_vpk(VitaStage_03_Materials.vpk VSTG00003 vstage_03_materials.self
        VERSION 01.00
        NAME "VitaStage 03 Materials"
    )
else()
    target_link_libraries(vstage_03_materials PRIVATE VitaStage::VitaStage)
endif()
