# SPDX-License-Identifier: GPL-3.0-or-later
#
# sh_achievements: the player's achievements, their definitions (gamedata/achievements/) and achievements.json.
add_library(sh_achievements STATIC achievements.cpp)

target_compile_features(sh_achievements PRIVATE cxx_std_20)
target_include_directories(sh_achievements PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(sh_achievements PRIVATE sh_common)
target_compile_options(sh_achievements PRIVATE
    $<$<OR:$<CXX_COMPILER_ID:GNU>,$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:AppleClang>>:-Wall -Wextra -Wpedantic>)
