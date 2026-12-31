# SPDX-License-Identifier: MIT
add_executable(vstage_02_cube main.c)
set_target_properties(vstage_02_cube PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
)
target_compile_options(vstage_02_cube PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(VITA)
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    target_link_libraries(vstage_02_cube PRIVATE VitaStage::VitaStage SceCtrl_stub)
    vita_create_self(vstage_02_cube.self vstage_02_cube)
    vita_create_vpk(VitaStage_02_Cube.vpk VSTG00002 vstage_02_cube.self
        VERSION 01.00
        NAME "VitaStage 02 Cube"
    )
else()
    target_link_libraries(vstage_02_cube PRIVATE VitaStage::VitaStage)
endif()
