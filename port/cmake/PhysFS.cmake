# PhysicsFS for the CMake ports (docs/FILE_IO_PLAN.md).
#
# mugen_enable_physfs(<target>) adds the read-only asset-pack backend behind
# src/assetio.c. It is opt-in: the ports default it OFF, and the desktop GNU
# Make build has the same switch (MUGEN_PHYSFS=1) with the same source list, so
# a pack behaves the same way everywhere it is enabled.
#
# Only the pieces the engine uses are compiled -- the platform driver, the
# directory mount and the ZIP archiver. The other archivers are switched off
# with PHYSFS_SUPPORTS_* rather than built and dropped. The vendored source is
# consumed as-is (zlib licence, third_party/physfs/LICENSE.txt); this build
# never patches it.
#
# The platform files are the ones PhysicsFS 3.3.0 expects for each target:
# Android needs the JNI-aware driver (PHYSFS_AndroidInit), Vita needs the sceIo
# driver, and a POSIX host uses posix+unix. Enabling this on Android or Vita has
# NOT been verified on hardware; see docs/BUILDING.md.

function(mugen_enable_physfs target)
    set(physfs_dir "${MUGEN_ROOT}/third_party/physfs")
    if(NOT EXISTS "${physfs_dir}/src/physfs.c")
        message(FATAL_ERROR
            "MUGEN_PHYSFS is on but ${physfs_dir}/src/physfs.c is missing.\n"
            "third_party/physfs must be present in the source tree.")
    endif()

    if(ANDROID)
        # Android defines PHYSFS_PLATFORM_ANDROID *and* PHYSFS_PLATFORM_POSIX: the
        # JNI driver supplies only the base/pref directories, while file I/O,
        # mutexes and threads come from the POSIX one. Vita defines neither, so
        # its single driver carries everything.
        set(platform_srcs
            "${physfs_dir}/src/physfs_platform_android.c"
            "${physfs_dir}/src/physfs_platform_posix.c")
    elseif(VITA)
        set(platform_srcs "${physfs_dir}/src/physfs_platform_vita.c")
    else()
        set(platform_srcs
            "${physfs_dir}/src/physfs_platform_posix.c"
            "${physfs_dir}/src/physfs_platform_unix.c")
    endif()

    target_sources(${target} PRIVATE
        "${physfs_dir}/src/physfs.c"
        "${physfs_dir}/src/physfs_byteorder.c"
        "${physfs_dir}/src/physfs_unicode.c"
        ${platform_srcs}
        "${physfs_dir}/src/physfs_archiver_dir.c"
        "${physfs_dir}/src/physfs_archiver_unpacked.c"
        "${physfs_dir}/src/physfs_archiver_zip.c")

    target_include_directories(${target} PRIVATE "${physfs_dir}/src")
    target_compile_definitions(${target} PRIVATE
        MUGEN_PHYSFS=1
        PHYSFS_STATIC
        PHYSFS_SUPPORTS_7Z=0
        PHYSFS_SUPPORTS_GRP=0
        PHYSFS_SUPPORTS_WAD=0
        PHYSFS_SUPPORTS_CSM=0
        PHYSFS_SUPPORTS_HOG=0
        PHYSFS_SUPPORTS_MVL=0
        PHYSFS_SUPPORTS_QPAK=0
        PHYSFS_SUPPORTS_ROFS=0
        PHYSFS_SUPPORTS_SLB=0
        PHYSFS_SUPPORTS_ISO9660=0
        PHYSFS_SUPPORTS_VDF=0
        PHYSFS_SUPPORTS_LECARCHIVES=0
        PHYSFS_SUPPORTS_POD=0)

    message(STATUS "asset packs: PhysicsFS enabled for ${target}")
endfunction()
