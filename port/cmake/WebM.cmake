# Build the same pinned, decoding-only FFmpeg used by the Makefile targets.
function(mugen_enable_webm target root)
    set(source "${root}/third_party/ffmpeg-7.1.5")
    set(work "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg")
    if(NOT EXISTS "${source}/configure")
        message(FATAL_ERROR "WebM requires the pinned FFmpeg source: git submodule update --init third_party/ffmpeg-7.1.5")
    endif()
    # CMake is using Ninja, but FFmpeg's generated makefiles require GNU Make.
    find_program(MUGEN_WEBM_MAKE NAMES gmake make NO_CMAKE_FIND_ROOT_PATH)
    if(CMAKE_HOST_WIN32 AND MUGEN_WEBM_MAKE)
        # A Git/MSYS shell would put /c/... paths in the generated Makefile;
        # native devkit make cannot read those. Match the shell to make.
        get_filename_component(make_dir "${MUGEN_WEBM_MAKE}" DIRECTORY)
        find_program(MUGEN_WEBM_SH NAMES sh PATHS "${make_dir}" NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    else()
        find_program(MUGEN_WEBM_SH NAMES sh NO_CMAKE_FIND_ROOT_PATH)
    endif()
    if(NOT MUGEN_WEBM_SH OR NOT MUGEN_WEBM_MAKE)
        message(FATAL_ERROR "WebM needs a host POSIX shell and GNU Make (on Windows, use a devkit bin directory)")
    endif()

    if(ANDROID)
        # Pass the target triple, including API level, just as the NDK CMake
        # toolchain does. The compiler and binutils must all be from the NDK.
        set(platform --target-os=android --arch=aarch64 --enable-pic
            "--cc=${CMAKE_C_COMPILER} --target=${CMAKE_C_COMPILER_TARGET}"
            "--as=${CMAKE_C_COMPILER} --target=${CMAKE_C_COMPILER_TARGET}")
    else()
        # VitaSDK uses newlib. FFmpeg has no Vita OS profile; use its generic
        # profile and let the engine's SDL thread handle background decoding.
        set(platform --target-os=none --arch=arm --cpu=cortex-a9 --disable-asm
            --disable-pthreads "--cc=${CMAKE_C_COMPILER}" --extra-cflags=-fno-short-enums)
        # AVOptions read/write some enums as int. Keep that ABI in the sole
        # engine translation unit that includes FFmpeg, not in VitaSDK callers.
        set_property(SOURCE "${root}/src/video_bg.c" APPEND PROPERTY COMPILE_OPTIONS -fno-short-enums)
    endif()
    set(archives)
    foreach(lib avformat avcodec swscale avutil)
        list(APPEND archives "${work}/lib${lib}/lib${lib}.a")
    endforeach()
    add_custom_command(OUTPUT ${archives}
        COMMAND "${CMAKE_COMMAND}" -E remove_directory "${work}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${work}"
        COMMAND "${CMAKE_COMMAND}" -E chdir "${work}"
            "${MUGEN_WEBM_SH}" "${root}/tools/configure_webm.sh" "${source}" "${MUGEN_WEBM_SH}"
            --enable-cross-compile ${platform}
            "--ar=${CMAKE_AR}" "--nm=${CMAKE_NM}" "--ranlib=${CMAKE_RANLIB}" "--strip=${CMAKE_STRIP}"
        COMMAND "${CMAKE_COMMAND}" -E chdir "${work}" "${CMAKE_COMMAND}" -E env
            TMPDIR=./tmp TMP=./tmp TEMP=./tmp "${MUGEN_WEBM_MAKE}" -j4 -s V=1 "SHELL=${MUGEN_WEBM_SH}"
        DEPENDS "${source}/configure" "${root}/tools/configure_webm.sh" "${root}/port/cmake/WebM.cmake"
        COMMENT "Building pinned FFmpeg for WebM backgrounds"
        VERBATIM)
    add_custom_target(${target}_webm DEPENDS ${archives})
    add_dependencies(${target} ${target}_webm)
    target_compile_definitions(${target} PRIVATE MUGEN_VIDEO_BG=1)
    target_include_directories(${target} PRIVATE "${work}" "${source}")
    target_link_libraries(${target} PRIVATE ${archives})
endfunction()
