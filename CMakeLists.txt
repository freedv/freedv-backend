cmake_minimum_required(VERSION 3.16)

# Avoid warning about DOWNLOAD_EXTRACT_TIMESTAMP in CMake 3.24.
if (CMAKE_VERSION VERSION_GREATER_EQUAL "3.24.0")
        cmake_policy(SET CMP0135 NEW)
endif()

# Built on its own (packaging, CI) rather than as part of another project
# (e.g. freedv-gui's FetchContent). Some defaults below differ between the
# two. (PROJECT_IS_TOP_LEVEL needs CMake 3.21.)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(FREEDV_BACKEND_IS_TOP_LEVEL ON)
else()
    set(FREEDV_BACKEND_IS_TOP_LEVEL OFF)
endif()

# Left to the project that includes this one, when there is one.
if(FREEDV_BACKEND_IS_TOP_LEVEL)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum OS X deployment version")
endif()

set(PROJECT_NAME freedv-backend)
set(PROJECT_VERSION 2.0.0)
set(PROJECT_DESCRIPTION "Common backend code shared by FreeDV projects")
set(PROJECT_HOMEPAGE_URL "https://freedv.org")

# Makes FreeDV overridden CMake platform available for ARM MinGW builds.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/")

if(APPLE)
    project(
        ${PROJECT_NAME}
        VERSION ${PROJECT_VERSION}
        DESCRIPTION ${PROJECT_DESCRIPTION}
        HOMEPAGE_URL ${PROJECT_HOMEPAGE_URL}
        LANGUAGES C CXX OBJCXX
    )
else()
    project(
        ${PROJECT_NAME}
        VERSION ${PROJECT_VERSION}
        DESCRIPTION ${PROJECT_DESCRIPTION}
        HOMEPAGE_URL ${PROJECT_HOMEPAGE_URL}
        LANGUAGES C CXX
    )
endif(APPLE)

# The libraries' soname/install name changes with the major version.
set(FREEDV_BACKEND_SOVERSION ${PROJECT_VERSION_MAJOR})

include(GNUInstallDirs)

# Build universal ARM64 and x86_64 binaries on Mac.
if(BUILD_OSX_UNIVERSAL)
set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64")
endif(BUILD_OSX_UNIVERSAL)

# Mandate a minimum of C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

#
# Packaging options. See "Packaging" in README.md.
#

# Every dependency from the system (find_package()/pkg-config), never
# downloaded or built here: what a distribution package wants. Each
# FREEDV_BACKEND_USE_SYSTEM_* option below defaults to it; and with it on, a
# dependency that can't be found is an error rather than something to build.
option(FREEDV_BACKEND_SYSTEM_DEPS "Use only installed dependencies; never download or build them" OFF)
option(FREEDV_BACKEND_USE_SYSTEM_RADE "Use an installed librade (find_package(rade)) rather than building rade_c" ${FREEDV_BACKEND_SYSTEM_DEPS})
option(FREEDV_BACKEND_USE_SYSTEM_RNNOISE "Use an installed RNNoise (pkg-config rnnoise) rather than building FreeDV's fork" ${FREEDV_BACKEND_SYSTEM_DEPS})
option(FREEDV_BACKEND_USE_SYSTEM_YYJSON "Use an installed yyjson (find_package(yyjson)) rather than the copy in src/3rdparty" ${FREEDV_BACKEND_SYSTEM_DEPS})
option(FREEDV_BACKEND_USE_SYSTEM_WEBSOCKETPP "Use an installed websocketpp (find_package(websocketpp)) rather than the copy in src/3rdparty" ${FREEDV_BACKEND_SYSTEM_DEPS})

# Shared rather than static libraries. Only when built on its own: as part of
# another project, BUILD_SHARED_LIBS is that project's business.
if(FREEDV_BACKEND_IS_TOP_LEVEL AND BUILD_SHARED_LIBS)
    set(_fdv_shared_default ON)
else()
    set(_fdv_shared_default OFF)
endif()
option(FREEDV_BACKEND_SHARED "Build shared libraries (libfdv_*.so.${FREEDV_BACKEND_SOVERSION}) instead of static ones" ${_fdv_shared_default})
if(FREEDV_BACKEND_SHARED)
    set(FREEDV_BACKEND_LIBRARY_TYPE SHARED)
    # The static libraries built here for dependencies end up inside them.
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
else()
    set(FREEDV_BACKEND_LIBRARY_TYPE STATIC)
endif()

# Dependencies bundled into the build (rather than found on the system) are
# recorded here, for the installed package to set up again (see
# cmake/FreeDVBackendConfig.cmake.in).
set(FREEDV_BACKEND_BUNDLED_DEPS "" CACHE INTERNAL "")

# Helpers
include(cmake/CheckLibraryUsable.cmake)
include(cmake/FreeDVBackendHelpers.cmake)

# Compile backend dependencies
include(cmake/BuildRADE.cmake)
include(cmake/BuildRNNoise.cmake)

if(NOT DISABLE_TLS_SUPPORT)
    message(STATUS "Enabling TLS support for FreeDV Reporter")

    # ENABLE_TLS_SUPPORT is applied via target_compile_definitions() on fdv_util/
    # fdv_reporting (not add_definitions() here) so it also propagates to
    # consumers outside this subproject, like FlexTcpTask in freedv-integrations.
    # TcpConnectionHandler's layout depends on this macro, so every TU that sees
    # it must agree, or subclasses silently corrupt adjacent members at runtime.

    if(USE_STATIC_LIBRESSL AND FREEDV_BACKEND_SYSTEM_DEPS)
        message(FATAL_ERROR "USE_STATIC_LIBRESSL builds LibreSSL, which FREEDV_BACKEND_SYSTEM_DEPS rules out.")
    endif()
    if(NOT USE_STATIC_LIBRESSL)
        find_package(OpenSSL)
        if(OpenSSL_FOUND)
            CheckLibraryUsable(OPENSSL_USABLE
                SYMBOL SSL_CTX_new HEADER openssl/ssl.h
                LIBRARIES OpenSSL::SSL OpenSSL::Crypto)
            if (OPENSSL_USABLE)
                message(STATUS "Using OpenSSL for TLS support.")
            else()
                message(STATUS "OpenSSL is not usable, ignoring found library")
                set(OpenSSL_FOUND 0)
            endif()
        endif(OpenSSL_FOUND)
    endif(NOT USE_STATIC_LIBRESSL)
    if(USE_STATIC_LIBRESSL OR NOT OpenSSL_FOUND)
        freedv_backend_require_system_dep("OpenSSL" "install OpenSSL's development files, or pass -DDISABLE_TLS_SUPPORT=1")
        message(STATUS "Will attempt static build of LibreSSL.")
        include(cmake/BuildLibreSSL.cmake)
    endif(USE_STATIC_LIBRESSL OR NOT OpenSSL_FOUND)
else(NOT DISABLE_TLS_SUPPORT)
    message(STATUS "Disabling TLS support; FreeDV Reporter will connect via non-TLS only.")
endif(NOT DISABLE_TLS_SUPPORT)

# Look for libebur128 (loudness measurement)
if(NOT USE_STATIC_EBUR128)
    message(STATUS "Looking for ebur128...")
    find_library(LIBEBUR128 ebur128)
    find_path(LIBEBUR128_INCLUDE_DIR ebur128.h)
    message(STATUS "  ebur128 library: ${LIBEBUR128}")
    message(STATUS "  ebur128 headers: ${LIBEBUR128_INCLUDE_DIR}")
    if(LIBEBUR128 AND LIBEBUR128_INCLUDE_DIR)
        CheckLibraryUsable(LIBEBUR128_USABLE
            SYMBOL ebur128_init HEADER ebur128.h
            LIBRARIES ${LIBEBUR128} INCLUDE_DIRS ${LIBEBUR128_INCLUDE_DIR})
    endif(LIBEBUR128 AND LIBEBUR128_INCLUDE_DIR)
endif(NOT USE_STATIC_EBUR128)
if(LIBEBUR128_USABLE AND NOT USE_STATIC_EBUR128)
    freedv_backend_system_dep(ebur128 LIBRARY ${LIBEBUR128} INCLUDE_DIRS ${LIBEBUR128_INCLUDE_DIR})
else()
    freedv_backend_require_system_dep("libebur128" "install libebur128's development files")
    message(STATUS "Will attempt static build of ebur128.")
    include(cmake/BuildEbur128.cmake)
endif()
# (Kept for projects that link ${LIBEBUR128} themselves.)
set(LIBEBUR128 FreeDVBackend::ebur128)

# Samplerate Library
#
if(NOT USE_STATIC_SAMPLERATE)
    message(STATUS "Looking for samplerate...")
    find_library(LIBSAMPLERATE samplerate)
    find_path(LIBSAMPLERATE_INCLUDE_DIR samplerate.h)
    message(STATUS "  samplerate library: ${LIBSAMPLERATE}")
    message(STATUS "  samplerate headers: ${LIBSAMPLERATE_INCLUDE_DIR}")
    if(LIBSAMPLERATE AND LIBSAMPLERATE_INCLUDE_DIR)
        CheckLibraryUsable(LIBSAMPLERATE_USABLE
            SYMBOL src_new HEADER samplerate.h
            LIBRARIES ${LIBSAMPLERATE} INCLUDE_DIRS ${LIBSAMPLERATE_INCLUDE_DIR})
    endif(LIBSAMPLERATE AND LIBSAMPLERATE_INCLUDE_DIR)
endif(NOT USE_STATIC_SAMPLERATE)
if(LIBSAMPLERATE_USABLE AND NOT USE_STATIC_SAMPLERATE)
    freedv_backend_system_dep(samplerate LIBRARY ${LIBSAMPLERATE} INCLUDE_DIRS ${LIBSAMPLERATE_INCLUDE_DIR})
else()
    freedv_backend_require_system_dep("libsamplerate" "install libsamplerate's development files")
    message(STATUS "Will attempt static build of samplerate.")
    include(cmake/BuildSamplerate.cmake)
endif()

# Enable CTest tests for freedv-gui
option(BUILD_BACKEND_UNITTESTS "Build unit test binaries." OFF)
if(BUILD_BACKEND_UNITTESTS)
message(STATUS "Enabling unit tests.")
enable_testing()
endif(BUILD_BACKEND_UNITTESTS)

# Diagnostic-only CSV logging (AgcStep), written to
# ~/agc_diag.csv for tuning and evaluation. Off by default since it does
# blocking file I/O from the real-time audio thread.
option(ENABLE_AUDIO_DIAG_LOGGING "Enable diagnostic CSV logging in the audio leveler/limiter pipeline step. Not for production builds." OFF)

add_subdirectory(src)

#
# Installation: the libraries, their headers (under
# include/freedv-backend), a CMake package (find_package(freedv-backend)) and
# a pkg-config file. On by default only when built on its own, so that a
# project including this one doesn't install it too.
#
option(FREEDV_BACKEND_INSTALL "Generate install rules" ${FREEDV_BACKEND_IS_TOP_LEVEL})
if(FREEDV_BACKEND_INSTALL)
    include(cmake/InstallFreeDVBackend.cmake)
endif(FREEDV_BACKEND_INSTALL)
