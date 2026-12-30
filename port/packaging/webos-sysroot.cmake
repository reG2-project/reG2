# The LG webOS TV build (32-bit ARM), against the system root of the webOS NDK (openlgtv/buildroot-nc4, glibc 2.12,
# GCC 12's C++ library and start files) unpacked in GTA2_WEBOS_NDK (ci.sh); compiled with clang, linked with lld.
# Libraries are searched there and in CMAKE_PREFIX_PATH only, never on the build machine.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)
set(GTA2_WEBOS_NDK $ENV{GTA2_WEBOS_NDK})
set(CMAKE_SYSROOT ${GTA2_WEBOS_NDK}/arm-webos-linux-gnueabi/sysroot)
set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_AR llvm-ar CACHE FILEPATH "")
set(CMAKE_RANLIB llvm-ranlib CACHE FILEPATH "")
set(CMAKE_C_COMPILER_TARGET arm-webos-linux-gnueabi)
set(CMAKE_CXX_COMPILER_TARGET arm-webos-linux-gnueabi)
set(CMAKE_C_COMPILER_EXTERNAL_TOOLCHAIN ${GTA2_WEBOS_NDK})
set(CMAKE_CXX_COMPILER_EXTERNAL_TOOLCHAIN ${GTA2_WEBOS_NDK})
# The NDK's own target: Cortex-A9 with NEON, soft-float calls (the TVs' system libraries).
set(CMAKE_C_FLAGS_INIT "-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=softfp")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=cortex-a9 -mfpu=neon -mfloat-abi=softfp")
set(CMAKE_LINKER_TYPE LLD)
# glibc 2.12 keeps clock_gettime in librt, which the static libstdc++ calls.
set(CMAKE_C_STANDARD_LIBRARIES "-lrt" CACHE STRING "")
set(CMAKE_CXX_STANDARD_LIBRARIES "-lrt" CACHE STRING "")
set(CMAKE_FIND_ROOT_PATH ${CMAKE_PREFIX_PATH})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(ENV{PKG_CONFIG_SYSROOT_DIR} ${CMAKE_SYSROOT})
set(ENV{PKG_CONFIG_LIBDIR} ${CMAKE_SYSROOT}/usr/lib/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig)
