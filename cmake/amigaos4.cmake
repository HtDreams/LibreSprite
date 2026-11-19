# CMake toolchain para AmigaOS 4 (compilador cruzado ppc-amigaos, newlib)
#
#   cmake -DCMAKE_TOOLCHAIN_FILE=cmake/amigaos4.cmake \
#         -DAMIGAOS4_TOOLCHAIN=/ruta/toolchain -DAMIGAOS4_DEPS=/ruta/deps \
#         -DGEN_EXECUTABLE=/ruta/gen-del-anfitrion ..
#
# AMIGAOS4_TOOLCHAIN: prefijo del gcc cruzado (bin/ppc-amigaos-gcc, ppc-amigaos/SDK)
# AMIGAOS4_DEPS:      prefijo con las librerías estáticas (include, lib):
#                     zlib, libpng, libjpeg, giflib, freetype, pixman, libarchive,
#                     tinyxml2, SDL2 (libSDL2.a del SDK) y SDL2_image

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR powerpc)
set(AMIGAOS4 ON CACHE BOOL "AmigaOS 4" FORCE)

if(NOT AMIGAOS4_TOOLCHAIN)
  set(AMIGAOS4_TOOLCHAIN $ENV{AMIGAOS4_TOOLCHAIN})
endif()
if(NOT AMIGAOS4_DEPS)
  set(AMIGAOS4_DEPS $ENV{AMIGAOS4_DEPS})
endif()
# Las variables pasan a try_compile
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES AMIGAOS4_TOOLCHAIN AMIGAOS4_DEPS)

set(CMAKE_C_COMPILER   ${AMIGAOS4_TOOLCHAIN}/bin/ppc-amigaos-gcc)
set(CMAKE_CXX_COMPILER ${AMIGAOS4_TOOLCHAIN}/bin/ppc-amigaos-g++)
set(CMAKE_AR           ${AMIGAOS4_TOOLCHAIN}/bin/ppc-amigaos-ar CACHE FILEPATH "")
set(CMAKE_RANLIB       ${AMIGAOS4_TOOLCHAIN}/bin/ppc-amigaos-ranlib CACHE FILEPATH "")
set(CMAKE_STRIP        ${AMIGAOS4_TOOLCHAIN}/bin/ppc-amigaos-strip CACHE FILEPATH "")

set(AMIGAOS4_SDK ${AMIGAOS4_TOOLCHAIN}/ppc-amigaos/SDK)

# G3 en adelante (genérico, como los demás ports), newlib, interfaces inline
set(CMAKE_C_FLAGS_INIT   "-mcrt=newlib -D__USE_INLINE__ -mcpu=750 -include limits.h")
set(CMAKE_CXX_FLAGS_INIT "-mcrt=newlib -D__USE_INLINE__ -mcpu=750 -include limits.h")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-mcrt=newlib -athread=native")

set(CMAKE_FIND_ROOT_PATH ${AMIGAOS4_DEPS} ${AMIGAOS4_SDK}/local/newlib ${AMIGAOS4_SDK}/local/common)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_FIND_LIBRARY_SUFFIXES .a)


# pkg-config: solo los .pc de las dependencias cruzadas, nunca los del anfitrión
set(ENV{PKG_CONFIG_LIBDIR} "${AMIGAOS4_DEPS}/lib/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
set(ENV{PKG_CONFIG_SYSROOT_DIR} "")
