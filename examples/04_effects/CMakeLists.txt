# SPDX-License-Identifier: MIT
add_executable(vstage_04_effects main.cpp)
set_target_properties(vstage_04_effects PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
)
target_include_directories(vstage_04_effects PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common)
target_compile_options(vstage_04_effects PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(VITA)
    include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)
    target_link_libraries(vstage_04_effects PRIVATE VitaStage::VitaStage SceCtrl_stub)
    vita_create_self(vstage_04_effects.self vstage_04_effects)
    vita_create_vpk(VitaStage_04_Effects.vpk VSTG00004 vstage_04_effects.self
        VERSION 01.00
        NAME "VitaStage 04 Effects"
    )
else()
    target_link_libraries(vstage_04_effects PRIVATE VitaStage::VitaStage)
endif()
