# SPDX-License-Identifier: GPL-3.0-or-later
#
# sh_update: the update check (check_updates): the release answer, the version order and the thread that asks.
# The HTTP request is the platform's (src/platform/http_get.cpp), handed in as a Fetcher.
find_package(Threads REQUIRED)
add_library(sh_update STATIC update_check.cpp)
target_compile_features(sh_update PUBLIC cxx_std_20)
target_include_directories(sh_update PUBLIC ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(sh_update PUBLIC sh_common Threads::Threads PRIVATE sh_log)
if(NOT MSVC)
    target_compile_options(sh_update PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(sh_update PROPERTIES POSITION_INDEPENDENT_CODE ON)
