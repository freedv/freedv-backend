# librade, as the target rade::rade (the name rade_c's installed CMake
# package gives it), with "rade" kept as another name for it.
#
# - FREEDV_BACKEND_USE_SYSTEM_RADE: an installed librade (rade_c's
#   find_package(rade) package, API 2.5 or later).
# - Otherwise rade_c is built here, from RADE_C_URL (a local checkout or
#   tarball; RADE_C_URL_HASH checks the latter) or else from GitHub at the
#   commit below. With install rules on, it's installed along with the
#   backend, which then finds it as above.
# - RADE_C_SOURCE_DIR and RADE_C_BINARY_DIR: a rade_c checkout already
#   built elsewhere, linked as it is (for working on rade_c and the backend
#   together). It has to have been built with the options rade_c is given
#   below.

# Pinned to a commit so builds don't change underneath us: rade_c has no
# releases, and its main branch moves (V2 work lands there); move it
# deliberately, re-running the tests. This is main with freedv/rade_c#42
# merged: rade_speech.h (LPCNet analysis, FARGAN synthesis and bandwidth
# expansion behind librade's API), API 2.5 (librade.so.2), and Opus 1.6.1.
set(RADE_C_GIT_TAG 28d4483acf7e4926a198b55d4efe1727d1b8dec5)

set(RADE_C_URL "" CACHE STRING "Local rade_c checkout or tarball to build instead of downloading rade_c")
set(RADE_C_URL_HASH "" CACHE STRING "Hash of the RADE_C_URL tarball, e.g. SHA256=...")
set(RADE_C_SOURCE_DIR "" CACHE PATH "Path to an already-built local rade_c checkout to link against instead of downloading and building rade_c. Must have been configured/built with this same project's RADE_CMAKE_ARGS (see BuildRADE.cmake). Requires RADE_C_BINARY_DIR to also be set.")
set(RADE_C_BINARY_DIR "" CACHE PATH "Path to the build directory produced by building the rade_c checkout referenced by RADE_C_SOURCE_DIR (contains src/librade). Requires RADE_C_SOURCE_DIR to also be set.")
set(FREEDV_BACKEND_TEST_SPEECH_WAV "" CACHE FILEPATH "Speech for the tests that need it (default: rade_c's wav/all.wav, when rade_c is built here)")

if(FREEDV_BACKEND_USE_SYSTEM_RADE)
    find_package(rade 2.5 CONFIG REQUIRED)
    message(STATUS "Using installed librade ${rade_VERSION} (${rade_DIR})")
    set_target_properties(rade::rade PROPERTIES IMPORTED_GLOBAL TRUE)
    set(FREEDV_BACKEND_RADE_BUNDLED OFF)
elseif(RADE_C_SOURCE_DIR OR RADE_C_BINARY_DIR)
    if(NOT RADE_C_SOURCE_DIR OR NOT RADE_C_BINARY_DIR)
        message(FATAL_ERROR "RADE_C_SOURCE_DIR and RADE_C_BINARY_DIR must both be set to link a local rade_c build.")
    endif()
    if(NOT EXISTS "${RADE_C_SOURCE_DIR}/src")
        message(FATAL_ERROR "RADE_C_SOURCE_DIR (${RADE_C_SOURCE_DIR}) does not look like a rade_c checkout (missing src/ directory).")
    endif()
    message(STATUS "Linking local rade_c build (source: ${RADE_C_SOURCE_DIR}, binary: ${RADE_C_BINARY_DIR}) instead of downloading and building rade_c.")
    add_library(rade::rade SHARED IMPORTED GLOBAL)
    set_target_properties(rade::rade PROPERTIES
        IMPORTED_LOCATION "${RADE_C_BINARY_DIR}/src/librade${CMAKE_SHARED_LIBRARY_SUFFIX}"
        IMPORTED_IMPLIB   "${RADE_C_BINARY_DIR}/src/librade${CMAKE_IMPORT_LIBRARY_SUFFIX}"
        INTERFACE_INCLUDE_DIRECTORIES "${RADE_C_SOURCE_DIR}/src"
    )
    list(APPEND FREEDV_PACKAGE_SEARCH_PATHS ${RADE_C_BINARY_DIR}/src)
    set(rade_BINARY_DIR ${RADE_C_BINARY_DIR})
    set(rade_SOURCE_DIR ${RADE_C_SOURCE_DIR})
    # (Installed from its build directory, as one built here is.)
    set(FREEDV_BACKEND_RADE_BUNDLED ON)

    if(NOT FREEDV_BACKEND_TEST_SPEECH_WAV)
        set(FREEDV_BACKEND_TEST_SPEECH_WAV "${RADE_C_SOURCE_DIR}/wav/all.wav")
    endif()
else()
    set(RADE_CMAKE_ARGS -DBUILD_OSX_UNIVERSAL=${BUILD_OSX_UNIVERSAL})

    if(CMAKE_CROSSCOMPILING)
        # build_rade is a separate `cmake` run, which processes the toolchain
        # file again and with it CMake's platform defaults for
        # CMAKE_C_STANDARD_LIBRARIES/CMAKE_CXX_STANDARD_LIBRARIES (e.g.
        # "-lkernel32 -luser32 ..."), losing what the parent project added to
        # them after project() (e.g. freedv-gui's -lssp for Ubuntu's
        # gcc-mingw-w64). Pass this configure's values on instead.
        list(APPEND RADE_CMAKE_ARGS
            "-DCMAKE_C_STANDARD_LIBRARIES=${CMAKE_C_STANDARD_LIBRARIES}"
            "-DCMAKE_CXX_STANDARD_LIBRARIES=${CMAKE_CXX_STANDARD_LIBRARIES}")
    endif()

    # rade_c builds Opus from its 1.6.1 release tarball by default (SHA-256
    # checked, model data included, no autogen.sh). Pass RADE_OPUS_URL (and
    # RADE_OPUS_URL_HASH) to use a local copy of the tarball, or an unpacked
    # directory, e.g. to build without network access.
    if(RADE_OPUS_URL)
        list(APPEND RADE_CMAKE_ARGS -DOPUS_URL=${RADE_OPUS_URL})
    endif()
    if(RADE_OPUS_URL_HASH)
        list(APPEND RADE_CMAKE_ARGS -DOPUS_URL_HASH=${RADE_OPUS_URL_HASH})
    endif()

    # Installed (if it is) where the backend is, with its own install rules:
    # see cmake/InstallFreeDVBackend.cmake.
    list(APPEND RADE_CMAKE_ARGS
        -DCMAKE_INSTALL_PREFIX=${CMAKE_INSTALL_PREFIX}
        -DCMAKE_INSTALL_LIBDIR=${CMAKE_INSTALL_LIBDIR}
        -DCMAKE_INSTALL_INCLUDEDIR=${CMAKE_INSTALL_INCLUDEDIR})

    # rade_c is itself a CMake project, built as a nested ExternalProject
    # rather than via add_subdirectory(), so it gets this build's toolchain,
    # compiler launcher (ccache) and flags passed on explicitly. (Opus is
    # built inside rade_c by its own nested ExternalProject; rade_c passes
    # its flags on to that.)
    freedv_backend_ep_cmake_args(RADE_CMAKE_CACHE_ARGS)

    if(RADE_C_URL)
        message(STATUS "Building rade_c from ${RADE_C_URL}")
        set(RADE_C_SOURCE_ARGS URL ${RADE_C_URL})
        if(RADE_C_URL_HASH)
            list(APPEND RADE_C_SOURCE_ARGS URL_HASH ${RADE_C_URL_HASH})
        endif()
    else()
        freedv_backend_require_system_dep("librade" "install rade_c (https://github.com/freedv/rade_c), pass -DFREEDV_BACKEND_USE_SYSTEM_RADE=1 and point CMAKE_PREFIX_PATH at it if needed, or pass RADE_C_URL")
        set(RADE_C_SOURCE_ARGS
            GIT_REPOSITORY https://github.com/freedv/rade_c
            GIT_TAG ${RADE_C_GIT_TAG}
            GIT_SUBMODULES "")
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.17")
            list(APPEND RADE_C_SOURCE_ARGS GIT_SUBMODULES_RECURSE NO)
        endif()
    endif()

    include(ExternalProject)
    ExternalProject_Add(build_rade
       SOURCE_DIR rade_src
       BINARY_DIR rade_build
       ${RADE_C_SOURCE_ARGS}
       CMAKE_ARGS ${RADE_CMAKE_ARGS}
       CMAKE_CACHE_ARGS ${RADE_CMAKE_CACHE_ARGS}
       INSTALL_COMMAND ""
    )

    ExternalProject_Get_Property(build_rade BINARY_DIR)
    ExternalProject_Get_Property(build_rade SOURCE_DIR)
    # (The include directory has to exist at configure time.)
    file(MAKE_DIRECTORY ${SOURCE_DIR}/src)
    add_library(rade::rade SHARED IMPORTED GLOBAL)
    add_dependencies(rade::rade build_rade)
    set_target_properties(rade::rade PROPERTIES
        IMPORTED_LOCATION "${BINARY_DIR}/src/librade${CMAKE_SHARED_LIBRARY_SUFFIX}"
        IMPORTED_IMPLIB   "${BINARY_DIR}/src/librade${CMAKE_IMPORT_LIBRARY_SUFFIX}"
        INTERFACE_INCLUDE_DIRECTORIES "${SOURCE_DIR}/src"
    )
    list(APPEND FREEDV_PACKAGE_SEARCH_PATHS ${BINARY_DIR}/src)
    set(rade_BINARY_DIR ${BINARY_DIR})
    set(rade_SOURCE_DIR ${SOURCE_DIR})
    set(FREEDV_BACKEND_RADE_BUNDLED ON)

    if(NOT FREEDV_BACKEND_TEST_SPEECH_WAV)
        set(FREEDV_BACKEND_TEST_SPEECH_WAV "${SOURCE_DIR}/wav/all.wav")
    endif()
endif()

add_library(rade ALIAS rade::rade)

# The vocoders (LPCNet, FARGAN, BBWENet) are reached through rade_speech.h, so
# nothing here needs Opus's headers or the libopus.a librade is built with.
