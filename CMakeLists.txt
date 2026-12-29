# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
project(QuadM VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(QUADM_BUILD_HUB "Build the SDL hub executable" ON)
option(QUADM_BUILD_TESTS "Build headless tests" ON)
set(QUADM_SDL_SOURCE "${CMAKE_SOURCE_DIR}/deps/src/SDL" CACHE PATH
    "Pinned SDL source tree fetched by scripts/setup")

# Warnings for QuadM's own targets only (not the SDL subproject).
if(MSVC)
  set(QUADM_WARNINGS /W4)
else()
  set(QUADM_WARNINGS -Wall -Wextra)
endif()

# SDL-free core of the hub: libretro host, ROM verification, travel, AM2R link, tracker (UAT).
add_library(quadm_core STATIC
  src/libretro_host.cpp
  src/rom_verify.cpp
  src/travel.cpp
  src/am2r.cpp
  src/resume.cpp
  src/slots.cpp
  src/seed.cpp
  src/process.cpp
  src/json.cpp
  src/logic.cpp
  src/fill.cpp
  src/varia_bosses.cpp
  src/mzm_patch.cpp
  src/mf_patch.cpp
  src/sm_patch.cpp
  src/maprando.cpp
  src/randomize.cpp
  src/delivery.cpp
  src/sprites.cpp
  src/standins.cpp
  src/hint.cpp
  src/tracker.cpp
  src/uat.cpp
  src/netconn.cpp
  src/wsclient.cpp
  src/archipelago.cpp
  src/sha256.cpp)
# Embed both sets of room labels so older seeds and ledgers can still use their original keys.
set(sm_room_table "${CMAKE_CURRENT_SOURCE_DIR}/data/patch/maprando-locations.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sm_room_table}")
file(READ "${sm_room_table}" SM_ROOM_TABLE)
configure_file(src/sm_room_table.h.in generated/sm_room_table.h @ONLY)
set(sm_title_art "${CMAKE_CURRENT_SOURCE_DIR}/tools/maprando/src/quadm-title.txt")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sm_title_art}")
file(STRINGS "${sm_title_art}" sm_title_rows)
string(JOIN "\",\n    \"" SM_TITLE_ROWS ${sm_title_rows})
configure_file(src/sm_title_art.h.in generated/sm_title_art.h @ONLY)
target_include_directories(quadm_core PUBLIC src PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# PNG read/write for the stand-in sprite bank: stb_image (fetched by scripts/setup, pinned).
set(QUADM_STB_IMAGE "${CMAKE_SOURCE_DIR}/deps/src/stb/stb_image.h")
set(QUADM_STB_IMAGE_WRITE "${CMAKE_SOURCE_DIR}/deps/src/stb/stb_image_write.h")
if(EXISTS "${QUADM_STB_IMAGE}" AND EXISTS "${QUADM_STB_IMAGE_WRITE}")
  add_library(quadm_stb_image STATIC src/stb_image_impl.c)
  target_compile_definitions(quadm_stb_image PRIVATE QUADM_STB_IMAGE_FILE="${QUADM_STB_IMAGE}"
                             QUADM_STB_IMAGE_WRITE_FILE="${QUADM_STB_IMAGE_WRITE}")
  target_link_libraries(quadm_core PUBLIC quadm_stb_image)
  # the real declarations, not copies: stb 1.18 made the PNG stride a ptrdiff_t, and an `int`
  # copy of it broke on Windows x64 (the upper half of the stack argument was garbage)
  target_compile_definitions(quadm_core PRIVATE QUADM_HAVE_STB_IMAGE=1
                             QUADM_STB_IMAGE_FILE="${QUADM_STB_IMAGE}"
                             QUADM_STB_IMAGE_WRITE_FILE="${QUADM_STB_IMAGE_WRITE}")
else()
  message(WARNING "stb_image not found (run scripts/setup): no stand-in sprites")
endif()

# bzip2 decodes the MZM apworld's base patch (BSDIFF40). The pinned source from deps.lock is
# built in when scripts/setup has fetched it; otherwise the system library is used.
set(QUADM_BZIP2_SOURCE "${CMAKE_SOURCE_DIR}/deps/src/bzip2" CACHE PATH "Pinned bzip2 source")
if(EXISTS "${QUADM_BZIP2_SOURCE}/bzlib.c")
  add_library(quadm_bz2 STATIC
    ${QUADM_BZIP2_SOURCE}/blocksort.c ${QUADM_BZIP2_SOURCE}/huffman.c ${QUADM_BZIP2_SOURCE}/crctable.c
    ${QUADM_BZIP2_SOURCE}/randtable.c ${QUADM_BZIP2_SOURCE}/compress.c ${QUADM_BZIP2_SOURCE}/decompress.c
    ${QUADM_BZIP2_SOURCE}/bzlib.c)
  target_include_directories(quadm_bz2 PUBLIC ${QUADM_BZIP2_SOURCE})
  target_link_libraries(quadm_core PUBLIC quadm_bz2)
else()
  find_package(BZip2 REQUIRED)
  target_link_libraries(quadm_core PUBLIC BZip2::BZip2)
endif()
find_package(Threads REQUIRED)
target_link_libraries(quadm_core PUBLIC ${CMAKE_DL_LIBS} Threads::Threads)

# The AM2R installer (DECISIONS.md #43): miniz unzips, xdelta3 applies the AM2R patches and liblzma
# (xz) decodes their secondary compression. All three are pinned in deps.lock and built in, so a
# release installs AM2R with no other tools.
set(QUADM_MINIZ_SOURCE "${CMAKE_SOURCE_DIR}/deps/src/miniz" CACHE PATH "Pinned miniz source")
set(QUADM_XDELTA_SOURCE "${CMAKE_SOURCE_DIR}/deps/src/xdelta/xdelta3" CACHE PATH "Pinned xdelta3 source")
set(QUADM_XZ_SOURCE "${CMAKE_SOURCE_DIR}/deps/src/xz" CACHE PATH "Pinned xz source")
if(EXISTS "${QUADM_MINIZ_SOURCE}/miniz.c" AND EXISTS "${QUADM_XDELTA_SOURCE}/xdelta3.c")
  set(QUADM_HAVE_AM2R_INSTALL ON)
  file(WRITE "${CMAKE_BINARY_DIR}/miniz/miniz_export.h" "#pragma once\n#define MINIZ_EXPORT\n")
  add_library(quadm_miniz STATIC ${QUADM_MINIZ_SOURCE}/miniz.c ${QUADM_MINIZ_SOURCE}/miniz_tdef.c
              ${QUADM_MINIZ_SOURCE}/miniz_tinfl.c ${QUADM_MINIZ_SOURCE}/miniz_zip.c)
  target_include_directories(quadm_miniz PUBLIC ${QUADM_MINIZ_SOURCE} "${CMAKE_BINARY_DIR}/miniz")
  # the PopTracker pack is written as a zip (DECISIONS.md #59); without miniz, as a folder
  target_link_libraries(quadm_core PUBLIC quadm_miniz)
  target_compile_definitions(quadm_core PRIVATE QUADM_HAVE_MINIZ=1)
  if(EXISTS "${QUADM_XZ_SOURCE}/CMakeLists.txt")
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)   # xz's own tests: not QuadM's (they would join ctest, unbuilt)
    add_subdirectory(${QUADM_XZ_SOURCE} ${CMAKE_BINARY_DIR}/xz EXCLUDE_FROM_ALL)
    # a build folder configured before BUILD_TESTING was off keeps xz's test list, and ctest reads it
    file(REMOVE "${CMAKE_BINARY_DIR}/xz/CTestTestfile.cmake")
    set(QUADM_LZMA liblzma)
  else()
    find_package(LibLZMA REQUIRED)
    set(QUADM_LZMA LibLZMA::LibLZMA)
  endif()
  # xdelta3 is one translation unit (xdelta3.c includes the rest); the decoder only, see the file
  add_library(quadm_xdelta STATIC src/xdelta_apply.c)
  target_include_directories(quadm_xdelta PRIVATE ${QUADM_XDELTA_SOURCE})
  target_link_libraries(quadm_xdelta PUBLIC ${QUADM_LZMA})
  target_compile_options(quadm_xdelta PRIVATE -w)   # third-party code; QuadM's warnings don't apply
  add_library(quadm_am2r_install STATIC src/am2r_install.cpp)
  target_link_libraries(quadm_am2r_install PUBLIC quadm_core quadm_miniz quadm_xdelta)
  target_compile_options(quadm_am2r_install PRIVATE ${QUADM_WARNINGS})
else()
  message(WARNING "miniz/xdelta3 not found (run scripts/setup): no quadm-install-am2r")
endif()
if(WIN32)
  target_link_libraries(quadm_core PUBLIC ws2_32 ole32)   # ole32: muting a parked AM2R (COM)
endif()

# TLS for Archipelago servers (DECISIONS.md #61): Mbed TLS, pinned in deps.lock as its release
# tarball. Without it the hub still joins rooms over plain ws://, and says so for wss://.
set(QUADM_MBEDTLS_SOURCE "${CMAKE_SOURCE_DIR}/deps/src/mbedtls" CACHE PATH "Pinned Mbed TLS source")
if(EXISTS "${QUADM_MBEDTLS_SOURCE}/CMakeLists.txt")
  set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
  set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
  set(TF_PSA_CRYPTO_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
  set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "" FORCE)
  set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "" FORCE)
  set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "" FORCE)
  add_subdirectory(${QUADM_MBEDTLS_SOURCE} ${CMAKE_BINARY_DIR}/mbedtls EXCLUDE_FROM_ALL)
  target_link_libraries(quadm_core PUBLIC mbedtls mbedx509 tfpsacrypto)
  target_compile_definitions(quadm_core PRIVATE QUADM_HAVE_MBEDTLS=1)
  if(WIN32)
    target_link_libraries(quadm_core PUBLIC crypt32 bcrypt)   # the Windows root store; entropy
  endif()
else()
  message(WARNING "Mbed TLS not found (run scripts/setup): Archipelago over plain ws:// only")
endif()
target_compile_options(quadm_core PRIVATE ${QUADM_WARNINGS})

# Seed generator (no SDL): reads data/logic/*.json, writes a seed file.
add_executable(quadm-seed src/seedgen_main.cpp)
target_link_libraries(quadm-seed PRIVATE quadm_core)
target_compile_options(quadm-seed PRIVATE ${QUADM_WARNINGS})
target_compile_definitions(quadm-seed PRIVATE QUADM_VERSION="${PROJECT_VERSION}")

# Stand-in sprite bank (no SDL): the user's games -> userdata/sprites (DECISIONS.md #31).
add_executable(quadm-sprites src/sprites_main.cpp)
target_link_libraries(quadm-sprites PRIVATE quadm_core)
target_compile_options(quadm-sprites PRIVATE ${QUADM_WARNINGS})
if(MINGW)
  target_link_options(quadm-sprites PRIVATE -static-libgcc -static-libstdc++)
endif()

# AM2R installer (no SDL): the player's AM2R 1.1 zip -> userdata/am2r* (DECISIONS.md #43).
if(QUADM_HAVE_AM2R_INSTALL)
  add_executable(quadm-install-am2r src/install_am2r_main.cpp)
  target_link_libraries(quadm-install-am2r PRIVATE quadm_am2r_install)
  target_compile_options(quadm-install-am2r PRIVATE ${QUADM_WARNINGS})
  if(MINGW)
    target_link_options(quadm-install-am2r PRIVATE -static-libgcc -static-libstdc++)
  endif()
endif()

# Seed writer (no SDL): seed file + the user's ROM -> randomized ROM.
add_executable(quadm-patch src/patch_main.cpp)
target_link_libraries(quadm-patch PRIVATE quadm_core)
target_compile_options(quadm-patch PRIVATE ${QUADM_WARNINGS})
if(MINGW)
  target_link_options(quadm-patch PRIVATE -static-libgcc -static-libstdc++)
endif()

if(QUADM_BUILD_HUB)
  if(NOT EXISTS "${QUADM_SDL_SOURCE}/CMakeLists.txt")
    message(FATAL_ERROR "SDL source not found at ${QUADM_SDL_SOURCE}. Run scripts/setup first.")
  endif()
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  add_subdirectory("${QUADM_SDL_SOURCE}" "${CMAKE_BINARY_DIR}/SDL" EXCLUDE_FROM_ALL)

  add_executable(quadm src/main.cpp src/input.cpp src/music.cpp)
  target_link_libraries(quadm PRIVATE quadm_core SDL3::SDL3-static)
  target_compile_options(quadm PRIVATE ${QUADM_WARNINGS})
  target_compile_definitions(quadm PRIVATE QUADM_VERSION="${PROJECT_VERSION}")
  # Title music: stb_vorbis decodes AM2R's Ogg files (fetched by scripts/setup, pinned in deps.lock).
  # Without it the hub builds and runs silently on the title screen.
  set(QUADM_STB_VORBIS "${CMAKE_SOURCE_DIR}/deps/src/stb/stb_vorbis.c")
  if(EXISTS "${QUADM_STB_VORBIS}")
    add_library(stb_vorbis STATIC src/stb_vorbis_impl.c)
    target_compile_definitions(stb_vorbis PRIVATE QUADM_STB_VORBIS_FILE="${QUADM_STB_VORBIS}")
    target_link_libraries(quadm PRIVATE stb_vorbis)
    target_compile_definitions(quadm PRIVATE QUADM_HAVE_VORBIS=1)
  else()
    message(WARNING "stb_vorbis not found (run scripts/setup): no title music")
  endif()
  if(MINGW)
    target_link_options(quadm PRIVATE -static-libgcc -static-libstdc++)
  endif()
endif()

if(QUADM_BUILD_TESTS)
  enable_testing()
  add_library(fake_core MODULE tests/fake_core.c)
  set_target_properties(fake_core PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
  add_executable(quadm_tests tests/host_test.cpp)
  target_link_libraries(quadm_tests PRIVATE quadm_core)
  target_compile_options(quadm_tests PRIVATE ${QUADM_WARNINGS})
  target_compile_definitions(quadm_tests PRIVATE QUADM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
  if(QUADM_HAVE_AM2R_INSTALL)
    target_link_libraries(quadm_tests PRIVATE quadm_am2r_install)
    target_compile_definitions(quadm_tests PRIVATE QUADM_HAVE_AM2R_INSTALL=1)
  endif()
  add_dependencies(quadm_tests fake_core)
  add_test(NAME host COMMAND quadm_tests $<TARGET_FILE:fake_core>)
  # Keep the host's ledger, tracker pack and other fixtures in this build.
  set(host_test_tmp "${CMAKE_CURRENT_BINARY_DIR}/Testing/host-tmp")
  file(MAKE_DIRECTORY "${host_test_tmp}")
  set_tests_properties(host PROPERTIES
    ENVIRONMENT "TMPDIR=${host_test_tmp};TMP=${host_test_tmp};TEMP=${host_test_tmp}")
endif()
