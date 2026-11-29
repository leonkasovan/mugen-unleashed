# Build the same pinned, decoding-only FFmpeg used by the Makefile targets.
function(mugen_enable_webm target root)
    set(source "${root}/third_party/ffmpeg-7.1.5")
    set(work "${CMAKE_CURRENT_BINARY_DIR}/ffmpeg")
    if(NOT EXISTS "${source}/configure")
        message(FATAL_ERROR "WebM requires the pinned FFmpeg source: sh tools/fetch_ffmpeg.sh")
    endif()
    # CMake is using Ninja, but FFmpeg's generated makefiles require GNU Make.
    if(CMAKE_HOST_WIN32)
        # Search PATH in directory order for a matched pair. find_program with
        # NAMES gmake make can pick an unrelated gmake.exe later on PATH ahead
        # of the devkit's make.exe. A Git/MSYS sh is also not interchangeable
        # with the devkit's sh: it can write paths native make cannot read.
        # Don't cache the pair: a reconfigure must pick up PATH changes.
        set(webm_make "")
        set(webm_sh "")
        file(TO_CMAKE_PATH "$ENV{PATH}" host_paths)
        foreach(dir IN LISTS host_paths)
            if(NOT IS_DIRECTORY "${dir}" OR NOT EXISTS "${dir}/sh.exe")
                continue()
            endif()
            foreach(name make.exe gmake.exe)
                if(EXISTS "${dir}/${name}")
                    set(webm_make "${dir}/${name}")
                    set(webm_sh "${dir}/sh.exe")
                    break()
                endif()
            endforeach()
            if(webm_make)
                break()
            endif()
        endforeach()
    else()
        find_program(webm_make NAMES gmake make NO_CMAKE_FIND_ROOT_PATH)
        find_program(webm_sh NAMES sh NO_CMAKE_FIND_ROOT_PATH)
    endif()
    if(NOT webm_sh OR NOT webm_make)
        message(FATAL_ERROR "WebM needs a host POSIX shell and GNU Make (on Windows, put a devkit bin directory containing both on PATH)")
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
            "${webm_sh}" "${root}/tools/configure_webm.sh" "${source}" "${webm_sh}"
            --enable-cross-compile ${platform}
            "--ar=${CMAKE_AR}" "--nm=${CMAKE_NM}" "--ranlib=${CMAKE_RANLIB}" "--strip=${CMAKE_STRIP}"
        COMMAND "${CMAKE_COMMAND}" -E chdir "${work}" "${CMAKE_COMMAND}" -E env
            TMPDIR=./tmp TMP=./tmp TEMP=./tmp "${webm_make}" -j4 -s V=1 "SHELL=${webm_sh}"
        DEPENDS "${source}/configure" "${root}/tools/configure_webm.sh" "${root}/port/cmake/WebM.cmake"
        COMMENT "Building pinned FFmpeg for WebM backgrounds"
        VERBATIM)
    add_custom_target(${target}_webm DEPENDS ${archives})
    add_dependencies(${target} ${target}_webm)
    target_compile_definitions(${target} PRIVATE MUGEN_VIDEO_BG=1)
    target_include_directories(${target} PRIVATE "${work}" "${source}")
    target_link_libraries(${target} PRIVATE ${archives})
endfunction()
