# Each of the backend's C/C++ library dependencies (RNNoise, libebur128,
# libsamplerate) is reached through one target, FreeDVBackend::<name>,
# whether it was found on the system or built here. That way the libraries
# link the same name either way, and the installed CMake package
# (FreeDVBackendConfig.cmake) only has to create those targets again: from
# the system's copy, or from the copy installed with the backend.

# freedv_backend_require_system_dep(<description> <hint>)
#
# Called where a dependency is about to be downloaded/built because no usable
# copy was found: an error instead with FREEDV_BACKEND_SYSTEM_DEPS.
function(freedv_backend_require_system_dep DESCRIPTION HINT)
    if(FREEDV_BACKEND_SYSTEM_DEPS)
        message(FATAL_ERROR "${DESCRIPTION} wasn't found (or can't be used with this toolchain), and FREEDV_BACKEND_SYSTEM_DEPS rules out building it: ${HINT}.")
    endif()
endfunction()

# freedv_backend_system_dep(<name> LIBRARY <library> [INCLUDE_DIRS <dir>...])
#
# <name> comes from the system: <library> is a path or an imported target.
function(freedv_backend_system_dep NAME)
    cmake_parse_arguments(ARG "" "LIBRARY" "INCLUDE_DIRS" ${ARGN})
    add_library(FreeDVBackend::${NAME} INTERFACE IMPORTED GLOBAL)
    set_property(TARGET FreeDVBackend::${NAME} PROPERTY INTERFACE_LINK_LIBRARIES "${ARG_LIBRARY}")
    if(ARG_INCLUDE_DIRS)
        set_property(TARGET FreeDVBackend::${NAME} PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${ARG_INCLUDE_DIRS}")
    endif()
    set_property(GLOBAL APPEND PROPERTY FREEDV_BACKEND_SYSTEM_DEPS_LIST ${NAME})
endfunction()

# freedv_backend_bundled_dep(<name> TARGET <target> ARCHIVE <path>
#                            INCLUDE_DIRS <dir>... HEADERS <file>...)
#
# <name> is built here as the static library <target>, at <path> (which may
# be a generator expression). With install rules on, the archive is installed
# to <libdir>/freedv-backend and HEADERS (what the backend's headers include)
# to <includedir>/freedv-backend/3rdparty, where the installed package
# finds them.
function(freedv_backend_bundled_dep NAME)
    cmake_parse_arguments(ARG "" "TARGET;ARCHIVE" "INCLUDE_DIRS;HEADERS" ${ARGN})
    add_library(FreeDVBackend::${NAME} INTERFACE IMPORTED GLOBAL)
    set_property(TARGET FreeDVBackend::${NAME} PROPERTY INTERFACE_LINK_LIBRARIES "${ARG_TARGET}")
    if(ARG_INCLUDE_DIRS)
        set_property(TARGET FreeDVBackend::${NAME} PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${ARG_INCLUDE_DIRS}")
    endif()
    set_property(GLOBAL APPEND PROPERTY FREEDV_BACKEND_BUNDLED_DEPS_LIST ${NAME})
    set_property(GLOBAL PROPERTY FREEDV_BACKEND_BUNDLED_${NAME}_ARCHIVE "${ARG_ARCHIVE}")
    set_property(GLOBAL PROPERTY FREEDV_BACKEND_BUNDLED_${NAME}_HEADERS "${ARG_HEADERS}")
endfunction()

# freedv_backend_ep_build_type(<var>)
#
# The build type for dependencies built as nested CMake projects: this
# build's, unless that's Debug or unset, as they're slow unoptimized (RADE's
# neural networks especially) and not what anyone's debugging.
function(freedv_backend_ep_build_type VAR)
    if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo|MinSizeRel)$")
        set(${VAR} ${CMAKE_BUILD_TYPE} PARENT_SCOPE)
    else()
        set(${VAR} Release PARENT_SCOPE)
    endif()
endfunction()

# freedv_backend_dependency_flags(<var> <flags>)
#
# <flags> less what instruments this build for testing (sanitizers,
# coverage) or profile-guided optimization (-fprofile-*, and
# -ftemporal-profile, which clang rejects without -fprofile-generate), which
# the dependencies have never been built with: those have their own reports
# to give and would only add noise, or failures, here.
function(freedv_backend_dependency_flags VAR FLAGS)
    string(REGEX REPLACE "(^| )(-f(no-)?sanitize[^ ]*|--coverage|-f(cs-)?profile-[^ ]*|-ftemporal-profile|-fcoverage-[^ ]*)" "" _flags "${FLAGS}")
    string(STRIP "${_flags}" _flags)
    set(${VAR} "${_flags}" PARENT_SCOPE)
endfunction()

# freedv_backend_ep_cmake_args(<var>)
#
# Arguments for dependencies built as nested CMake projects
# (ExternalProject_Add()), which get a fresh CMakeCache.txt and so none of
# this build's settings unless they're passed on: the toolchain, compiler
# launcher (e.g. ccache), the flags a distribution's build sets
# (CMAKE_<LANG>_FLAGS and the linker flags) and PIC for shared builds.
function(freedv_backend_ep_cmake_args VAR)
    freedv_backend_ep_build_type(_build_type)
    foreach(_flags C_FLAGS CXX_FLAGS EXE_LINKER_FLAGS SHARED_LINKER_FLAGS MODULE_LINKER_FLAGS)
        freedv_backend_dependency_flags(_${_flags} "${CMAKE_${_flags}}")
    endforeach()
    set(_args
        -DCMAKE_BUILD_TYPE:STRING=${_build_type}
        -DCMAKE_OSX_DEPLOYMENT_TARGET:STRING=${CMAKE_OSX_DEPLOYMENT_TARGET}
        -DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}
        -DCMAKE_C_FLAGS:STRING=${_C_FLAGS}
        -DCMAKE_CXX_FLAGS:STRING=${_CXX_FLAGS}
        -DCMAKE_EXE_LINKER_FLAGS:STRING=${_EXE_LINKER_FLAGS}
        -DCMAKE_SHARED_LINKER_FLAGS:STRING=${_SHARED_LINKER_FLAGS}
        -DCMAKE_MODULE_LINKER_FLAGS:STRING=${_MODULE_LINKER_FLAGS})
    if(CMAKE_TOOLCHAIN_FILE)
        list(APPEND _args -DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_TOOLCHAIN_FILE})
    endif()
    if(CMAKE_C_COMPILER_LAUNCHER)
        list(APPEND _args -DCMAKE_C_COMPILER_LAUNCHER:STRING=${CMAKE_C_COMPILER_LAUNCHER})
    endif()
    if(CMAKE_CXX_COMPILER_LAUNCHER)
        list(APPEND _args -DCMAKE_CXX_COMPILER_LAUNCHER:STRING=${CMAKE_CXX_COMPILER_LAUNCHER})
    endif()
    if(CMAKE_POSITION_INDEPENDENT_CODE)
        list(APPEND _args -DCMAKE_POSITION_INDEPENDENT_CODE:BOOL=ON)
    endif()
    set(${VAR} ${_args} PARENT_SCOPE)
endfunction()

# freedv_backend_library_properties(<target>)
#
# For each of the backend's own libraries: its version (and soname, when
# shared), and a place in the installed package.
function(freedv_backend_library_properties TARGET)
    set_target_properties(${TARGET} PROPERTIES
        VERSION ${PROJECT_VERSION}
        SOVERSION ${FREEDV_BACKEND_SOVERSION}
        # (Only matters for shared libraries on Windows, which otherwise export
        # nothing: the code has no __declspec(dllexport) annotations.)
        WINDOWS_EXPORT_ALL_SYMBOLS ON)
    target_compile_options(${TARGET} PRIVATE ${WARNINGS_AS_ERRORS_FLAGS})
    set_property(GLOBAL APPEND PROPERTY FREEDV_BACKEND_LIBRARIES ${TARGET})

    # The name an installed backend has it under (find_package(freedv-backend)),
    # so a project including the backend's source can use the same names.
    add_library(FreeDVBackend::${TARGET} ALIAS ${TARGET})
endfunction()
