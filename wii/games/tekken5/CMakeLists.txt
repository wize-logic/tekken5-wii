# SPDX-License-Identifier: MIT
# Tekken 5 (SLUS-21059): the title's runner, ps2wii_tekken5 (off the Wii also ps2check_tekken5), from
# -DPS2_TEKKEN5_GENERATED=<the folder generate.sh wrote>.
#
# What is written for this game (everything else is the generic runtime, wii/README.md):
#   tekken5_vu1.cpp, tekken5_vu1_wii.S     its vector unit programs and the readers of its display lists
#   tekken5_ee.cpp, tekken5_ee_<what>.cpp  functions of its EE code as host code; the translation calls them where
#   tekken5_ee.txt, tekken5_ee_<what>.txt  these lists name them (eerecomp --natives: generate.sh joins the lists)
#   tekken5_ee_wii.S                       their matrix products in paired singles
#   tekken5_fight.cpp                      T5_FIGHT: a fight of the console against itself on a chosen stage
#   hot_units.txt                          Wii: the units of the translation a profile of the fight found hot
#   unit_heat.txt                          Wii: each unit's samples in a console profile of boot to fight (MEM2 placement)
#   arcade/                                the five games of Arcade History (placeholder: not translated yet)
set(PS2_TEKKEN5_GENERATED "" CACHE PATH "Tekken 5: the folder with the C++ generated for it (wii/games/tekken5/generate.sh)")
if(NOT PS2_TEKKEN5_GENERATED)
    return()
endif()
# (21 MB of code on the Wii, which has 24 MB of MEM1: built small there)
if(WL_PLATFORM STREQUAL "wii")
    set(PS2_TEKKEN5_FLAGS "-Os" CACHE STRING "Tekken 5: optimisation of the generated code")
else()
    set(PS2_TEKKEN5_FLAGS "${PS2_TITLE_FLAGS}" CACHE STRING "Tekken 5: optimisation of the generated code")
endif()
# (of the units that are not hot: 72 puts as much code in MEM2 as 40 of all the units did, 7.7 MB)
set(PS2_TEKKEN5_HI_SHARE "72" CACHE STRING "Tekken 5, Wii: percent of the units that are not hot placed in MEM2")
set(PS2_TEKKEN5_HOT_UNITS "${CMAKE_CURRENT_SOURCE_DIR}/hot_units.txt" CACHE FILEPATH "Tekken 5, Wii: the units built for speed")
set(PS2_TEKKEN5_HEAT "${CMAKE_CURRENT_SOURCE_DIR}/unit_heat.txt" CACHE FILEPATH "Tekken 5, Wii: the units' samples over the whole game (the coldest go to MEM2)")
# (a build may take only some of the host functions' files: a translation made with fewer lists, generate.sh's SKIP)
file(GLOB _ee_all RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS tekken5_ee_*.cpp)
set(PS2_TEKKEN5_EE_FILES "${_ee_all}" CACHE STRING "Tekken 5: the files of host functions beside tekken5_ee.cpp")

set(_vu tekken5_vu1.cpp)
set(_ee tekken5_ee.cpp ${PS2_TEKKEN5_EE_FILES})
set(_asm)
if(WL_PLATFORM STREQUAL "wii")
    # The vector unit programs like the compiled ones: a multiply and add as one instruction. The host functions are
    # not compared with anything on the Wii: a sum without the test for an infinity after it too (tekken5_ee.hpp,
    # settled). In paired singles: the skinning's vertex, half the console's instructions of the scalar sums, and the
    # host functions' matrix products.
    set_source_files_properties(${_vu} PROPERTIES COMPILE_OPTIONS "${PS2_WII_OPT};-ffp-contract=${PS2_WII_CONTRACT};${PS2_PATH_OPT}")
    set_source_files_properties(${_ee} PROPERTIES COMPILE_OPTIONS "${PS2_WII_OPT};-ffp-contract=${PS2_WII_CONTRACT};-DPS2_NATIVE_LOOSE=1")
    set(_asm tekken5_vu1_wii.S tekken5_ee_wii.S)
else()
    # (x86 and ppc-be give the compiled programs' and the translation's bits: the host functions' sums are the
    # translation's, one multiplication and one addition at a time)
    set_source_files_properties(${_vu} ${_ee} PROPERTIES COMPILE_OPTIONS "-O2;-ffp-contract=off")
endif()

ps2_add_title(tekken5
    GENERATED "${PS2_TEKKEN5_GENERATED}"
    SOURCES ${_vu} ${_ee} ${_asm} tekken5_fight.cpp arcade/arcade.cpp
    FLAGS "${PS2_TEKKEN5_FLAGS}"
    HI_SHARE "${PS2_TEKKEN5_HI_SHARE}"
    HOT_UNITS "${PS2_TEKKEN5_HOT_UNITS}"
    HEAT "${PS2_TEKKEN5_HEAT}")
