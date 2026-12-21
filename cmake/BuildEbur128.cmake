# Builds libebur128 here as FreeDVBackend::ebur128, from EBUR128_URL (a local
# checkout or tarball) or else from GitHub at the release below. Only when
# there's no usable system copy (see ../CMakeLists.txt).
set(EBUR128_VERSION "1.2.6")

set(EBUR128_URL "" CACHE STRING "Local libebur128 checkout or tarball to build instead of downloading it")
set(EBUR128_URL_HASH "" CACHE STRING "Hash of the EBUR128_URL tarball, e.g. SHA256=...")

# Static libraries on some platforms need PIC
set(EBUR128_CMAKE_ARGS -DWITH_STATIC_PIC=1 -DBUILD_SHARED_LIBS=0)

if(APPLE)
    set(EBUR128_CMAKE_ARGS ${EBUR128_CMAKE_ARGS} -DCMAKE_AR=${CMAKE_AR} -DCMAKE_RANLIB=${CMAKE_RANLIB})
endif(APPLE)

# libebur128 is itself a CMake project, built here as a nested
# ExternalProject configure/build rather than via add_subdirectory(), so it
# gets this build's toolchain, compiler launcher (ccache) and flags passed on
# explicitly.
freedv_backend_ep_cmake_args(EBUR128_CMAKE_CACHE_ARGS)

if(EBUR128_URL)
    set(EBUR128_SOURCE_ARGS URL ${EBUR128_URL})
    if(EBUR128_URL_HASH)
        list(APPEND EBUR128_SOURCE_ARGS URL_HASH ${EBUR128_URL_HASH})
    endif()
else()
    set(EBUR128_SOURCE_ARGS
        GIT_REPOSITORY https://github.com/jiixyj/libebur128.git
        GIT_TAG "v${EBUR128_VERSION}"
        GIT_SUBMODULES ""
        UPDATE_DISCONNECTED 1)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.17")
        list(APPEND EBUR128_SOURCE_ARGS GIT_SUBMODULES_RECURSE NO)
    endif()
endif()

# Build ebur128 library
include(ExternalProject)
ExternalProject_Add(build_ebur128
   SOURCE_DIR ebur128_src
   BINARY_DIR ebur128_build
   ${EBUR128_SOURCE_ARGS}
   CMAKE_ARGS ${EBUR128_CMAKE_ARGS}
   CMAKE_CACHE_ARGS ${EBUR128_CMAKE_CACHE_ARGS}
   # The patch step re-runs whenever its command changes (e.g. this build tree
   # is pointed at another checkout of this repository), against a tree that's
   # already patched; see apply_if_needed.cmake.
   PATCH_COMMAND ${CMAKE_COMMAND} -DPATCH_FILE=${CMAKE_CURRENT_LIST_DIR}/Ebur128_CMake.patch -P ${CMAKE_CURRENT_LIST_DIR}/patches/apply_if_needed.cmake
   INSTALL_COMMAND ""
)

ExternalProject_Get_Property(build_ebur128 BINARY_DIR)
ExternalProject_Get_Property(build_ebur128 SOURCE_DIR)
set(EBUR128_ARCHIVE "${BINARY_DIR}/libebur128${CMAKE_STATIC_LIBRARY_SUFFIX}")
add_library(ebur128 STATIC IMPORTED GLOBAL)
add_dependencies(ebur128 build_ebur128)
set_target_properties(ebur128 PROPERTIES IMPORTED_LOCATION "${EBUR128_ARCHIVE}")

# The library's link interface must name the "ebur128" imported target above
# (not a raw path) so that CMake's dependency graph actually orders the
# backend's build (headers included) after build_ebur128 -- otherwise nothing
# ties the two together and a parallel build can compile files that #include
# ebur128.h before it's even been cloned.
# (The include directories have to exist at configure time.)
file(MAKE_DIRECTORY ${SOURCE_DIR}/ebur128 ${BINARY_DIR})
freedv_backend_bundled_dep(ebur128
    TARGET ebur128
    ARCHIVE ${EBUR128_ARCHIVE}
    INCLUDE_DIRS ${SOURCE_DIR}/ebur128 ${BINARY_DIR}
    HEADERS ${SOURCE_DIR}/ebur128/ebur128.h)
