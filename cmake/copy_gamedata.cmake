# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 Vladislav Tislenko (keklick1337)
#
# POST_BUILD deploy of the repository's gamedata/ (the base game data) into the build
# folder's gamedata/ (cmake -DSRC_DIR=... -DDST_DIR=... -P). The first-run import writes raw/,
# convert/, tables/, maps/ and version.cfg into the same directory; the base data (items/,
# scripts/, ...) comes from the repository and never conflicts with it.
#
# Runs on every build, copy_if_different per file: a deployed base file that differs from the
# repository's is replaced (edit gamedata/ in the repository or ship a mod, not the build copy),
# and files the import wrote are never touched. A base file removed or renamed in the repository is deleted
# from the build folder too: the list of what was deployed is kept in DST_DIR/.base_files, and only files on
# that list are ever deleted (a file the import or the player put there is not on it).

file(GLOB_RECURSE GD_FILES RELATIVE "${SRC_DIR}" "${SRC_DIR}/*")
list(SORT GD_FILES)

set(GD_LIST "${DST_DIR}/.base_files")
if(EXISTS "${GD_LIST}")
    file(STRINGS "${GD_LIST}" GD_DEPLOYED)
    foreach(gd_old IN LISTS GD_DEPLOYED)
        # Only plain relative paths of the list (a damaged line must not reach outside the folder).
        if(gd_old STREQUAL "" OR gd_old MATCHES "(^/|^[A-Za-z]:|\\.\\.)")
            continue()
        endif()
        list(FIND GD_FILES "${gd_old}" gd_at)
        if(gd_at EQUAL -1 AND EXISTS "${DST_DIR}/${gd_old}" AND NOT IS_DIRECTORY "${DST_DIR}/${gd_old}")
            file(REMOVE "${DST_DIR}/${gd_old}")
            message(STATUS "copy_gamedata: removed ${gd_old} (no longer in the repository)")
        endif()
    endforeach()
endif()
foreach(gd_file IN LISTS GD_FILES)
    get_filename_component(gd_dir "${gd_file}" DIRECTORY)
    if(gd_dir)
        file(MAKE_DIRECTORY "${DST_DIR}/${gd_dir}")
    endif()
    # In-process copy where CMake has it: this runs on every build, and a process per file made a
    # build with nothing to do take seconds.
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.21)
        file(COPY_FILE "${SRC_DIR}/${gd_file}" "${DST_DIR}/${gd_file}" ONLY_IF_DIFFERENT)
    else()
        execute_process(COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${SRC_DIR}/${gd_file}" "${DST_DIR}/${gd_file}"
                RESULT_VARIABLE _rc)
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "copy_gamedata: failed to copy ${gd_file} (rc=${_rc})")
        endif()
    endif()
endforeach()

string(REPLACE ";" "\n" GD_LIST_TEXT "${GD_FILES}")
file(WRITE "${GD_LIST}.tmp" "${GD_LIST_TEXT}\n")
file(RENAME "${GD_LIST}.tmp" "${GD_LIST}")
