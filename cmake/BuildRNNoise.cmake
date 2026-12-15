# RNNoise, as the target FreeDVBackend::rnnoise (and rnnoise_inc, its
# headers alone, which freedv-gui uses).
#
# - FREEDV_BACKEND_USE_SYSTEM_RNNOISE: an installed RNNoise (pkg-config
#   "rnnoise"). Upstream's works; FreeDV's fork below is faster (see there).
# - Otherwise FreeDV's fork is built here, from RNNOISE_URL (a local checkout
#   or tarball) or else from GitHub at the commit below.

set(RNNOISE_URL "" CACHE STRING "Local RNNoise checkout or tarball to build instead of downloading FreeDV's fork")
set(RNNOISE_URL_HASH "" CACHE STRING "Hash of the RNNOISE_URL tarball, e.g. SHA256=...")

if(FREEDV_BACKEND_USE_SYSTEM_RNNOISE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(RNNOISE REQUIRED IMPORTED_TARGET GLOBAL rnnoise)
    message(STATUS "Using installed RNNoise ${RNNOISE_VERSION}")
    freedv_backend_system_dep(rnnoise LIBRARY PkgConfig::RNNOISE)
    add_library(rnnoise_inc INTERFACE)
    target_include_directories(rnnoise_inc INTERFACE ${RNNOISE_INCLUDE_DIRS})
    return()
endif()

freedv_backend_require_system_dep("RNNoise" "install RNNoise (pkg-config rnnoise) and pass -DFREEDV_BACKEND_USE_SYSTEM_RNNOISE=1, or pass RNNOISE_URL")
message(STATUS "Will build RNNoise")

# RNNoise builds via its own autotools ./configure && make invocation
# below, which is a separate build system CMake just shells out to -- it
# never sees CMAKE_C_COMPILER_LAUNCHER/CMAKE_CXX_COMPILER_LAUNCHER (e.g.
# ccache), since those only apply to CMake's own compile rules. Bake the
# launcher into CC/CXX instead so RNNoise's build gets cached the same way
# as the rest of the project.
if(CMAKE_C_COMPILER_LAUNCHER)
    set(RNNOISE_CC "${CMAKE_C_COMPILER_LAUNCHER} ${CMAKE_C_COMPILER}")
else()
    set(RNNOISE_CC "${CMAKE_C_COMPILER}")
endif()

if(CMAKE_CXX_COMPILER_LAUNCHER)
    set(RNNOISE_CXX "${CMAKE_CXX_COMPILER_LAUNCHER} ${CMAKE_CXX_COMPILER}")
else()
    set(RNNOISE_CXX "${CMAKE_CXX_COMPILER}")
endif()

# Our fork of xiph/rnnoise, which adds on top of upstream:
# - AArch64 runtime CPU detection, so generic AArch64 builds (Linux, Windows on
#   Arm) use the dot product instructions on CPUs that have them (-11 to -14%
#   rnnoise_process_frame() time), behind a single --enable-rtcd option that also
#   covers x86 (--enable-x86-rtcd is kept as an alias).
# - A faster NEON sparse_cgemv8x4() (four accumulators instead of two; -7% on an
#   Apple M1, bit-identical output).
# - The NEON sparse_sgemv8x4() from xiph/rnnoise#234. (This has no effect in the
#   default build, which compiles out the float weights it would be used with.)
# - The model's source files kept in the repository, so that building doesn't
#   download the model from media.xiph.org (and fail whenever that's down).
# Pinned to a commit so builds don't change underneath us. The commit is on the
# fork's arm-rtcd branch, not its main, so it's also tagged (freedv-1) to keep it
# fetchable if that branch is deleted or rewritten; tag any commit moved to here.
set(RNNOISE_REPO https://github.com/freedv/rnnoise.git)
set(RNNOISE_GIT_TAG fc853c0d8520e7d27d3c4347cd599eb4cc0f4387)

if(RNNOISE_URL)
    set(RNNOISE_SOURCE_ARGS URL ${RNNOISE_URL})
    if(RNNOISE_URL_HASH)
        list(APPEND RNNOISE_SOURCE_ARGS URL_HASH ${RNNOISE_URL_HASH})
    endif()
else()
    set(RNNOISE_SOURCE_ARGS GIT_REPOSITORY ${RNNOISE_REPO} GIT_TAG ${RNNOISE_GIT_TAG} UPDATE_DISCONNECTED 1)
endif()
if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.24")
    list(APPEND RNNOISE_SOURCE_ARGS DOWNLOAD_EXTRACT_TIMESTAMP NO)
endif()

# RNNoise's own optimization level, then this build's flags (a
# distribution's, say: hardening, debug info) so that they can override it;
# LDFLAGS likewise. RNNoise's configure defaults to -g -O2. With gcc on
# x86-64, -O3 vectorizes its plain C FFT and pitch code, which -O2 mostly
# doesn't: rnnoise_process_frame() went from 69.8 to 65.0 us per frame (-7%)
# with bit-identical output (gcc 16, AMD EPYC-Milan). Not applied elsewhere:
# clang (macOS) showed no difference, gcc on AArch64 showed no gain on a
# Raspberry Pi 4 and changed the output slightly, and the Windows builds
# (clang via llvm-mingw) haven't been measured.
if(${CMAKE_SYSTEM_PROCESSOR} MATCHES "x86" AND NOT APPLE AND NOT WIN32)
    set(RNNOISE_CFLAGS "-g -O3")
else()
    set(RNNOISE_CFLAGS "-g -O2")
endif()
freedv_backend_ep_build_type(_rnnoise_build_type)
string(TOUPPER "${_rnnoise_build_type}" _rnnoise_build_type)
freedv_backend_dependency_flags(_rnnoise_extra_cflags "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_${_rnnoise_build_type}}")
freedv_backend_dependency_flags(RNNOISE_LDFLAGS "${CMAKE_EXE_LINKER_FLAGS}")

if(APPLE)
    if(CMAKE_OSX_DEPLOYMENT_TARGET)
        set(_rnnoise_apple_min -mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET})
    else()
        set(_rnnoise_apple_min -mmacosx-version-min=11.0)
    endif()
    # autoconf's compiler-works check invokes CC (which CMake may resolve to the
    # Xcode toolchain's raw absolute cc path rather than /usr/bin/cc or `xcrun
    # cc`) without going through xcrun, so it doesn't auto-discover the default
    # SDK and fails with "ld: library 'System' not found". Pass -isysroot
    # explicitly so RNNoise's ./configure can actually link its test program.
    if(CMAKE_OSX_SYSROOT)
        set(RNNOISE_CFLAGS "${RNNOISE_CFLAGS} -isysroot ${CMAKE_OSX_SYSROOT} ${_rnnoise_apple_min}")
    else()
        set(RNNOISE_CFLAGS "${RNNOISE_CFLAGS} ${_rnnoise_apple_min}")
    endif()
endif(APPLE)
set(RNNOISE_CFLAGS "${RNNOISE_CFLAGS} ${_rnnoise_extra_cflags}")

# --enable-rtcd builds RNNoise's DNN kernels for more than one instruction set and
# picks the fastest one the CPU supports at runtime: SSE4.1/AVX2 on x86 and the dot
# product instructions on AArch64 (it's a no-op anywhere else).
set(CONFIGURE_COMMAND ./autogen.sh && ./configure --with-pic --disable-examples --disable-doc --disable-shared --enable-rtcd CC=${RNNOISE_CC} CXX=${RNNOISE_CXX} "LDFLAGS=${RNNOISE_LDFLAGS}")

if (CMAKE_CROSSCOMPILING)
set(CONFIGURE_COMMAND ${CONFIGURE_COMMAND} --host=${CMAKE_C_COMPILER_TARGET} --target=${CMAKE_C_COMPILER_TARGET})
endif (CMAKE_CROSSCOMPILING)

include(ExternalProject)

if(APPLE AND BUILD_OSX_UNIVERSAL)
# RNNoise ./configure doesn't behave properly when built as a universal binary;
# build it twice and use lipo to create a universal librnnoise.a instead.
ExternalProject_Add(build_rnnoise_x86
    ${RNNOISE_SOURCE_ARGS}
    BUILD_IN_SOURCE 1
    CONFIGURE_COMMAND ${CONFIGURE_COMMAND} --host=x86_64-apple-darwin --target=x86_64-apple-darwin "CFLAGS=-arch x86_64 ${RNNOISE_CFLAGS}"
    BUILD_COMMAND $(MAKE)
    INSTALL_COMMAND ""
)
ExternalProject_Add(build_rnnoise_arm
    ${RNNOISE_SOURCE_ARGS}
    BUILD_IN_SOURCE 1
    CONFIGURE_COMMAND ${CONFIGURE_COMMAND} --host=aarch64-apple-darwin --target=aarch64-apple-darwin "CFLAGS=-arch arm64 ${RNNOISE_CFLAGS}"
    BUILD_COMMAND $(MAKE)
    INSTALL_COMMAND ""
)

ExternalProject_Get_Property(build_rnnoise_arm BINARY_DIR)
ExternalProject_Get_Property(build_rnnoise_arm SOURCE_DIR)
set(RNNOISE_ARM_BINARY_DIR ${BINARY_DIR})
ExternalProject_Get_Property(build_rnnoise_x86 BINARY_DIR)
set(RNNOISE_X86_BINARY_DIR ${BINARY_DIR})

set(RNNOISE_ARCHIVE ${CMAKE_CURRENT_BINARY_DIR}/librnnoise${CMAKE_STATIC_LIBRARY_SUFFIX})
add_custom_command(
    OUTPUT ${RNNOISE_ARCHIVE}
    COMMAND lipo ${RNNOISE_ARM_BINARY_DIR}/.libs/librnnoise${CMAKE_STATIC_LIBRARY_SUFFIX} ${RNNOISE_X86_BINARY_DIR}/.libs/librnnoise${CMAKE_STATIC_LIBRARY_SUFFIX} -output ${RNNOISE_ARCHIVE} -create
    DEPENDS build_rnnoise_arm build_rnnoise_x86)

add_custom_target(
    librnnoise.a
    DEPENDS ${RNNOISE_ARCHIVE})
set(RNNOISE_BUILD_TARGET librnnoise.a)

else(APPLE AND BUILD_OSX_UNIVERSAL)

ExternalProject_Add(build_rnnoise
    ${RNNOISE_SOURCE_ARGS}
    BUILD_IN_SOURCE 1
    CONFIGURE_COMMAND ${CONFIGURE_COMMAND} "CFLAGS=${RNNOISE_CFLAGS}"
    BUILD_COMMAND $(MAKE)
    INSTALL_COMMAND ""
)

ExternalProject_Get_Property(build_rnnoise BINARY_DIR)
ExternalProject_Get_Property(build_rnnoise SOURCE_DIR)
set(RNNOISE_ARCHIVE ${BINARY_DIR}/.libs/librnnoise${CMAKE_STATIC_LIBRARY_SUFFIX})
set(RNNOISE_BUILD_TARGET build_rnnoise)
endif(APPLE AND BUILD_OSX_UNIVERSAL)

add_library(rnnoise STATIC IMPORTED GLOBAL)
add_dependencies(rnnoise ${RNNOISE_BUILD_TARGET})
set_target_properties(rnnoise PROPERTIES IMPORTED_LOCATION "${RNNOISE_ARCHIVE}")

# (The include directory has to exist at configure time.)
file(MAKE_DIRECTORY ${SOURCE_DIR}/include)
add_library(rnnoise_inc INTERFACE)
target_include_directories(rnnoise_inc INTERFACE ${SOURCE_DIR}/include)

freedv_backend_bundled_dep(rnnoise
    TARGET rnnoise
    ARCHIVE ${RNNOISE_ARCHIVE}
    INCLUDE_DIRS ${SOURCE_DIR}/include
    HEADERS ${SOURCE_DIR}/include/rnnoise.h)
