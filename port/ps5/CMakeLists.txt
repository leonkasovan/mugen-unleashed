cmake_minimum_required(VERSION 3.18)
project(mugen_ps5 LANGUAGES C)

get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(MUGEN_PS5_SDL "" CACHE PATH "Verified PS5 SDL2 bridge prefix")
set(MUGEN_PS5_PORTS "" CACHE PATH "PS5 PacBrew homebrew prefix")
foreach(prefix IN ITEMS MUGEN_PS5_SDL MUGEN_PS5_PORTS)
  if(NOT IS_DIRECTORY "${${prefix}}/include")
    message(FATAL_ERROR "${prefix} must point to a PS5 target prefix")
  endif()
endforeach()

file(GLOB engine CONFIGURE_DEPENDS "${root}/src/*.c")
file(GLOB lua CONFIGURE_DEPENDS "${root}/third_party/lua-5.1.4/src/*.c")
file(GLOB resample CONFIGURE_DEPENDS "${root}/third_party/libresample/src/*.c")
list(FILTER lua EXCLUDE REGEX "/(lua|luac|print)\\.c$")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${generated}")
file(GLOB configs CONFIGURE_DEPENDS "${root}/res/configs/*.cfg")
file(GLOB scripts CONFIGURE_DEPENDS "${root}/res/lua/*.lua")
set(embed "${root}/tools/embed_resources.sh")
add_custom_command(OUTPUT "${generated}/config_data.h"
  COMMAND sh "${embed}" "${root}/res/configs" "${generated}/config_data.h" config string cfg
  DEPENDS ${configs} "${embed}" VERBATIM)
add_custom_command(OUTPUT "${generated}/lua_scripts_data.h"
  COMMAND sh "${embed}" "${root}/res/lua" "${generated}/lua_scripts_data.h" lua hex lua vector.lua
  DEPENDS ${scripts} "${embed}" VERBATIM)

add_library(mugen_ps5 STATIC ${engine} ${lua} ${resample} startup.c paths.c libc.c diagnostics.c load_profile.c
  "${root}/third_party/glad-2.1/glad.c"
  "${root}/third_party/minizip-0.15/unzip.c"
  "${root}/third_party/lz4/lz4.c"
  "${generated}/config_data.h" "${generated}/lua_scripts_data.h")
set_property(SOURCE "${root}/src/main.c" APPEND PROPERTY COMPILE_DEFINITIONS main=MugenPs5_EngineMain)
set_property(SOURCE ${engine} APPEND PROPERTY COMPILE_OPTIONS
  -include "${root}/src/compat_linux.h")
target_compile_definitions(mugen_ps5 PRIVATE MUGEN_PS5=1 SDL_MAIN_HANDLED=1
  CONFIG_PORT_PATH="data/mugen.ps5.cfg")
target_compile_options(mugen_ps5 PRIVATE -std=gnu11 -fno-strict-aliasing
  -ffunction-sections -fdata-sections)
target_include_directories(mugen_ps5 BEFORE PRIVATE
  "${MUGEN_PS5_SDL}/include/SDL2" "${MUGEN_PS5_SDL}/include"
  "${MUGEN_PS5_PORTS}/include/SDL2" "${MUGEN_PS5_PORTS}/include"
  "${MUGEN_PS5_PORTS}/include/freetype2")
target_include_directories(mugen_ps5 PRIVATE "${generated}" "${root}/src"
  "${CMAKE_CURRENT_SOURCE_DIR}"
  "${root}/third_party/glad-2.1" "${root}/third_party/lua-5.1.4/src"
  "${root}/third_party/minizip-0.15" "${root}/third_party/lz4"
  "${root}/third_party/libresample/include")
include("${root}/port/cmake/Model3D.cmake")
mugen_enable_sprite_shaders(mugen_ps5 "${root}" desktop)
