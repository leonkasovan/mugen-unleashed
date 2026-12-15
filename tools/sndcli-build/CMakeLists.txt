cmake_minimum_required(VERSION 3.15)
project(mugen-sndcli LANGUAGES C)

get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build only static libraries" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "Skip upstream tests" FORCE)
set(BUILD_PROGRAMS OFF CACHE BOOL "Skip libsndfile programs" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "Skip libsndfile examples" FORCE)
set(ENABLE_CPACK OFF CACHE BOOL "Skip libsndfile packaging" FORCE)
set(ENABLE_PACKAGE_CONFIG OFF CACHE BOOL "Skip libsndfile package config" FORCE)
set(INSTALL_PKGCONFIG_MODULE OFF CACHE BOOL "Skip libsndfile pkg-config file" FORCE)
set(ENABLE_EXTERNAL_LIBS OFF CACHE BOOL "Skip system audio codecs" FORCE)
set(ENABLE_MPEG OFF CACHE BOOL "Skip MPEG codecs" FORCE)
set(MUGEN_SNDFILE_VORBIS_ONLY ON)
# The vendored releases predate CMake 4's removal of old policy versions.
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)

add_subdirectory("${ROOT}/third_party/libogg-1.3.6" libogg EXCLUDE_FROM_ALL)
add_subdirectory("${ROOT}/third_party/libvorbis-1.3.7" libvorbis EXCLUDE_FROM_ALL)
add_library(Vorbis::vorbisenc ALIAS vorbisenc)
add_subdirectory("${ROOT}/third_party/libsndfile-1.2.2" libsndfile EXCLUDE_FROM_ALL)

add_executable(sndcli ../sndcli.c)
set_target_properties(sndcli PROPERTIES
    C_STANDARD 11 C_STANDARD_REQUIRED YES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/..")
target_compile_options(sndcli PRIVATE -Wall -Wextra)
target_link_libraries(sndcli PRIVATE SndFile::sndfile)
