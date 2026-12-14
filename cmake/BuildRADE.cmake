if(CMAKE_CROSSCOMPILING)
    set(RADE_CMAKE_ARGS ${RADE_CMAKE_ARGS} -DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE})
endif()

set(RADE_CMAKE_ARGS ${RADE_CMAKE_ARGS} -DBUILD_OSX_UNIVERSAL=${BUILD_OSX_UNIVERSAL} -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE})

# rade_c builds Opus from its 1.6.1 release tarball by default (SHA-256
# checked, model data included, no autogen.sh). Pass RADE_OPUS_URL (and
# RADE_OPUS_URL_HASH) to use a local copy of the tarball, or an unpacked
# directory, e.g. to build without network access.
if(RADE_OPUS_URL)
    set(RADE_CMAKE_ARGS ${RADE_CMAKE_ARGS} -DOPUS_URL=${RADE_OPUS_URL})
endif()
if(RADE_OPUS_URL_HASH)
    set(RADE_CMAKE_ARGS ${RADE_CMAKE_ARGS} -DOPUS_URL_HASH=${RADE_OPUS_URL_HASH})
endif()

# rade_c is itself a CMake project, built here as a nested ExternalProject
# configure/build rather than via add_subdirectory(). That nested cmake
# invocation gets its own fresh CMakeCache.txt and doesn't inherit the
# parent project's CMAKE_C_COMPILER_LAUNCHER/CMAKE_CXX_COMPILER_LAUNCHER
# (e.g. ccache) automatically, so forward it explicitly. Note this only
# covers rade_c's own sources -- Opus is built inside rade_c via its own
# nested ExternalProject_Add (cmake/BuildOpus.cmake in that repo), which
# has the same gap but isn't addressed here.
if(CMAKE_C_COMPILER_LAUNCHER)
    set(RADE_CMAKE_ARGS ${RADE_CMAKE_ARGS} -DCMAKE_C_COMPILER_LAUNCHER=${CMAKE_C_COMPILER_LAUNCHER})
endif()
if(CMAKE_CXX_COMPILER_LAUNCHER)
    set(RADE_CMAKE_ARGS ${RADE_CMAKE_ARGS} -DCMAKE_CXX_COMPILER_LAUNCHER=${CMAKE_CXX_COMPILER_LAUNCHER})
endif()

# Pinned to a commit so builds don't change underneath us: rade_c has no
# releases, and its main branch moves (V2 work lands there); move it
# deliberately, re-running the tests. This is main with freedv/rade_c#42
# merged: rade_speech.h (LPCNet analysis, FARGAN synthesis and bandwidth
# expansion behind librade's API), API 2.5 (librade.so.2), and Opus 1.6.1.
set(RADE_C_GIT_TAG 28d4483acf7e4926a198b55d4efe1727d1b8dec5)

include(ExternalProject)
ExternalProject_Add(build_rade
   SOURCE_DIR rade_src
   BINARY_DIR rade_build
   GIT_REPOSITORY https://github.com/freedv/rade_c
   GIT_TAG ${RADE_C_GIT_TAG}
   GIT_SUBMODULES ""
   GIT_SUBMODULES_RECURSE NO
   CMAKE_ARGS ${RADE_CMAKE_ARGS}
   CMAKE_CACHE_ARGS -DCMAKE_BUILD_TYPE:STRING=Release -DCMAKE_OSX_DEPLOYMENT_TARGET:STRING=${CMAKE_OSX_DEPLOYMENT_TARGET} -DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}
   INSTALL_COMMAND ""
)

ExternalProject_Get_Property(build_rade BINARY_DIR)
ExternalProject_Get_Property(build_rade SOURCE_DIR)
add_library(rade SHARED IMPORTED)
add_dependencies(rade build_rade)
include_directories(${SOURCE_DIR}/src)
target_include_directories(rade INTERFACE ${SOURCE_DIR}/src)

set_target_properties(rade PROPERTIES
    IMPORTED_LOCATION "${BINARY_DIR}/src/librade${CMAKE_SHARED_LIBRARY_SUFFIX}"
    IMPORTED_IMPLIB   "${BINARY_DIR}/src/librade${CMAKE_IMPORT_LIBRARY_SUFFIX}"
)
list(APPEND FREEDV_PACKAGE_SEARCH_PATHS ${BINARY_DIR}/src)
set(rade_BINARY_DIR ${BINARY_DIR})
set(rade_SOURCE_DIR ${SOURCE_DIR})

# The vocoders (LPCNet, FARGAN, BBWENet) are reached through rade_speech.h, so
# nothing here needs Opus's headers or the libopus.a librade is built with.
