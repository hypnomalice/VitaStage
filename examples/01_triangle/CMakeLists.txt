# SPDX-License-Identifier: MIT
add_executable(vstage_01_triangle main.cpp)
set_target_properties(vstage_01_triangle PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)
target_compile_options(vstage_01_triangle PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(VITA)
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    target_link_libraries(vstage_01_triangle PRIVATE VitaStage::VitaStage SceCtrl_stub)
    vita_create_self(vstage_01_triangle.self vstage_01_triangle)
    vita_create_vpk(VitaStage_01_Triangle.vpk VSTG00001 vstage_01_triangle.self
        VERSION 01.00
        NAME "VitaStage 01 Triangle"
    )
else()
    target_link_libraries(vstage_01_triangle PRIVATE VitaStage::VitaStage)
endif()
