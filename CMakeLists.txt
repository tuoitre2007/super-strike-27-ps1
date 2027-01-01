cmake_minimum_required(VERSION 3.21)

project(
    SuperStrike27
    LANGUAGES    C ASM
    VERSION      1.0.0
    DESCRIPTION  "Super Strike 27 - PS1 3D Football for M15 Mini"
)

psn00bsdk_add_executable(sstrike GPREL
    src/ps1_main.c
    src/sim_core.c
    src/teams.c
)

target_include_directories(sstrike PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(sstrike PRIVATE -O2 -Wall -Wextra -std=c99 -fno-strict-aliasing)

psn00bsdk_target_incbin(sstrike PRIVATE tim_title    assets/title.tim)
psn00bsdk_target_incbin(sstrike PRIVATE tim_stadium  assets/stadium.tim)
psn00bsdk_target_incbin(sstrike PRIVATE vag_kick     assets/sfx_kick.vag)
psn00bsdk_target_incbin(sstrike PRIVATE vag_shoot    assets/sfx_shoot.vag)
psn00bsdk_target_incbin(sstrike PRIVATE vag_whistle  assets/sfx_whistle.vag)
psn00bsdk_target_incbin(sstrike PRIVATE vag_post     assets/sfx_post.vag)
psn00bsdk_target_incbin(sstrike PRIVATE vag_cheer    assets/sfx_cheer.vag)
psn00bsdk_target_incbin(sstrike PRIVATE vag_click    assets/sfx_click.vag)

psn00bsdk_add_cd_image(
    iso
    SuperStrike27
    iso.xml
    DEPENDS sstrike system.cnf
)
