# Install rules (FREEDV_BACKEND_INSTALL): the libraries; their headers, under
# <includedir>/freedv-backend; dependencies built here rather than found on
# the system; a CMake package, used as
#
#   find_package(freedv-backend 2 REQUIRED)
#   target_link_libraries(app PRIVATE FreeDVBackend::fdv_audio_pipeline)
#
# and a pkg-config file (freedv-backend.pc).
#
# The headers keep the source tree's layout (os/, util/, pipeline/,
# reporting/), so their relative includes (e.g. "../util/GenericFIFO.h")
# still work, and each library's directory is on its include path as in the
# source tree: code includes "RADETransmitStep.h", "logging/ulog.h" or
# "os/os_interface.h" the same way built against either.

if(NOT DISABLE_TLS_SUPPORT AND NOT OpenSSL_FOUND)
    message(WARNING "No install rules: TLS support uses the LibreSSL built here, which isn't installed with the backend. Use an installed OpenSSL, or pass -DDISABLE_TLS_SUPPORT=1.")
    return()
endif()

include(CMakePackageConfigHelpers)

set(FREEDV_BACKEND_INCLUDE_ROOT ${CMAKE_INSTALL_INCLUDEDIR}/freedv-backend)
set(FREEDV_BACKEND_CMAKE_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/freedv-backend)
# Dependencies built here: out of the way of the system's own copies.
set(FREEDV_BACKEND_PRIVATE_LIBDIR ${CMAKE_INSTALL_LIBDIR}/freedv-backend)
set(FREEDV_BACKEND_PRIVATE_INCLUDEDIR ${FREEDV_BACKEND_INCLUDE_ROOT}/3rdparty)

get_property(_fdv_libraries GLOBAL PROPERTY FREEDV_BACKEND_LIBRARIES)
foreach(_lib IN LISTS _fdv_libraries)
    target_include_directories(${_lib} INTERFACE $<INSTALL_INTERFACE:${FREEDV_BACKEND_INCLUDE_ROOT}>)
endforeach()

install(TARGETS ${_fdv_libraries}
    EXPORT FreeDVBackendTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})

install(DIRECTORY
        ${PROJECT_SOURCE_DIR}/src/os
        ${PROJECT_SOURCE_DIR}/src/util
        ${PROJECT_SOURCE_DIR}/src/pipeline
        ${PROJECT_SOURCE_DIR}/src/reporting
    DESTINATION ${FREEDV_BACKEND_INCLUDE_ROOT}
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp"
    PATTERN "test" EXCLUDE)

#
# The copies of yyjson and websocketpp in src/3rdparty, when used.
#
if(NOT FREEDV_BACKEND_USE_SYSTEM_YYJSON)
    install(TARGETS yyjson
        EXPORT FreeDVBackendTargets
        ARCHIVE DESTINATION ${FREEDV_BACKEND_PRIVATE_LIBDIR})
    install(FILES ${PROJECT_SOURCE_DIR}/src/3rdparty/yyjson/yyjson.h
        DESTINATION ${FREEDV_BACKEND_PRIVATE_INCLUDEDIR})
endif()
if(NOT FREEDV_BACKEND_USE_SYSTEM_WEBSOCKETPP)
    install(TARGETS fdv_websocketpp EXPORT FreeDVBackendTargets)
    install(DIRECTORY ${PROJECT_SOURCE_DIR}/src/3rdparty/websocketpp
        DESTINATION ${FREEDV_BACKEND_PRIVATE_INCLUDEDIR})
endif()

#
# rade_c, when built here: installed with its own install rules (librade,
# its headers under <includedir>/rade, and its CMake and pkg-config
# packages), into the same prefix. (--prefix: whatever the backend's install
# is given, e.g. by cmake --install --prefix; DESTDIR is passed on too.)
#
if(FREEDV_BACKEND_RADE_BUNDLED)
    install(CODE "
        message(STATUS \"Installing rade_c (${rade_BINARY_DIR})\")
        execute_process(
            COMMAND \"${CMAKE_COMMAND}\" --install \"${rade_BINARY_DIR}\" --prefix \"\${CMAKE_INSTALL_PREFIX}\"
            RESULT_VARIABLE _fdv_rade_install_result)
        if(_fdv_rade_install_result)
            message(FATAL_ERROR \"Installing rade_c failed\")
        endif()
    ")
endif()

#
# The installed package sets up each library dependency again: from the
# system, as found here, or from the copy built here and installed into
# <libdir>/freedv-backend (see FreeDVBackendHelpers.cmake). This builds that
# part of freedv-backend-config.cmake, and the matching pkg-config flags.
#
set(FREEDV_BACKEND_CONFIG_DEPS "")
set(_pc_requires "rade")
set(_pc_libs_private "")
set(_pc_cflags "")

get_property(_bundled GLOBAL PROPERTY FREEDV_BACKEND_BUNDLED_DEPS_LIST)
foreach(_dep IN LISTS _bundled)
    get_property(_archive GLOBAL PROPERTY FREEDV_BACKEND_BUNDLED_${_dep}_ARCHIVE)
    get_property(_headers GLOBAL PROPERTY FREEDV_BACKEND_BUNDLED_${_dep}_HEADERS)
    set(_name ${CMAKE_STATIC_LIBRARY_PREFIX}${_dep}${CMAKE_STATIC_LIBRARY_SUFFIX})
    install(FILES ${_archive} DESTINATION ${FREEDV_BACKEND_PRIVATE_LIBDIR} RENAME ${_name})
    install(FILES ${_headers} DESTINATION ${FREEDV_BACKEND_PRIVATE_INCLUDEDIR})
    string(APPEND FREEDV_BACKEND_CONFIG_DEPS "
# ${_dep}: built with the backend.
if(NOT TARGET FreeDVBackend::${_dep})
    add_library(FreeDVBackend::${_dep}_archive STATIC IMPORTED)
    set_target_properties(FreeDVBackend::${_dep}_archive PROPERTIES
        IMPORTED_LOCATION \"\${PACKAGE_PREFIX_DIR}/${FREEDV_BACKEND_PRIVATE_LIBDIR}/${_name}\")
    add_library(FreeDVBackend::${_dep} INTERFACE IMPORTED)
    set_target_properties(FreeDVBackend::${_dep} PROPERTIES
        INTERFACE_LINK_LIBRARIES FreeDVBackend::${_dep}_archive
        INTERFACE_INCLUDE_DIRECTORIES \"\${PACKAGE_PREFIX_DIR}/${FREEDV_BACKEND_PRIVATE_INCLUDEDIR}\")
endif()
")
    list(APPEND _pc_libs_private "-l${_dep}")
endforeach()

get_property(_system GLOBAL PROPERTY FREEDV_BACKEND_SYSTEM_DEPS_LIST)
foreach(_dep IN LISTS _system)
    if(_dep STREQUAL "rnnoise")
        string(APPEND FREEDV_BACKEND_CONFIG_DEPS "
# rnnoise: the system's (pkg-config).
if(NOT TARGET FreeDVBackend::rnnoise)
    find_dependency(PkgConfig)
    pkg_check_modules(FREEDV_BACKEND_RNNOISE REQUIRED IMPORTED_TARGET rnnoise)
    add_library(FreeDVBackend::rnnoise INTERFACE IMPORTED)
    set_target_properties(FreeDVBackend::rnnoise PROPERTIES
        INTERFACE_LINK_LIBRARIES PkgConfig::FREEDV_BACKEND_RNNOISE)
endif()
")
        list(APPEND _pc_requires rnnoise)
    elseif(_dep STREQUAL "websocketpp")
        string(APPEND FREEDV_BACKEND_CONFIG_DEPS "
# websocketpp: the system's (header-only).
if(NOT TARGET FreeDVBackend::websocketpp)
    find_path(FREEDV_BACKEND_WEBSOCKETPP_INCLUDE_DIR websocketpp/version.hpp)
    if(NOT FREEDV_BACKEND_WEBSOCKETPP_INCLUDE_DIR)
        set(freedv-backend_FOUND FALSE)
        set(freedv-backend_NOT_FOUND_MESSAGE \"websocketpp's headers weren't found\")
        return()
    endif()
    add_library(FreeDVBackend::websocketpp INTERFACE IMPORTED)
    set_target_properties(FreeDVBackend::websocketpp PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES \"\${FREEDV_BACKEND_WEBSOCKETPP_INCLUDE_DIR}\")
endif()
")
        get_target_property(_dirs FreeDVBackend::websocketpp INTERFACE_INCLUDE_DIRECTORIES)
        foreach(_dir IN LISTS _dirs)
            string(APPEND _pc_cflags " -I${_dir}")
        endforeach()
    else()
        # A library found with find_library()/find_path() (libebur128,
        # libsamplerate): found the same way again.
        if(_dep STREQUAL "ebur128")
            set(_header ebur128.h)
            set(_pc libebur128)
        else()
            set(_header samplerate.h)
            set(_pc samplerate)
        endif()
        string(APPEND FREEDV_BACKEND_CONFIG_DEPS "
# ${_dep}: the system's.
if(NOT TARGET FreeDVBackend::${_dep})
    find_library(FREEDV_BACKEND_${_dep}_LIBRARY ${_dep})
    find_path(FREEDV_BACKEND_${_dep}_INCLUDE_DIR ${_header})
    if(NOT FREEDV_BACKEND_${_dep}_LIBRARY OR NOT FREEDV_BACKEND_${_dep}_INCLUDE_DIR)
        set(freedv-backend_FOUND FALSE)
        set(freedv-backend_NOT_FOUND_MESSAGE \"${_dep} wasn't found\")
        return()
    endif()
    add_library(FreeDVBackend::${_dep} INTERFACE IMPORTED)
    set_target_properties(FreeDVBackend::${_dep} PROPERTIES
        INTERFACE_LINK_LIBRARIES \"\${FREEDV_BACKEND_${_dep}_LIBRARY}\"
        INTERFACE_INCLUDE_DIRECTORIES \"\${FREEDV_BACKEND_${_dep}_INCLUDE_DIR}\")
endif()
")
        list(APPEND _pc_requires ${_pc})
    endif()
endforeach()

# yyjson, OpenSSL and Threads come with packages of their own.
if(FREEDV_BACKEND_YYJSON_FROM STREQUAL "CMAKE")
    string(APPEND FREEDV_BACKEND_CONFIG_DEPS "\nfind_dependency(yyjson CONFIG)\n")
    # yyjson only has a pkg-config file from 0.9 on: without one, the library
    # itself goes in this one.
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(FREEDV_BACKEND_PC_YYJSON QUIET yyjson)
    endif()
    if(FREEDV_BACKEND_PC_YYJSON_FOUND)
        list(APPEND _pc_requires yyjson)
    else()
        get_target_property(_yyjson_library yyjson::yyjson LOCATION)
        get_filename_component(_yyjson_libdir "${_yyjson_library}" DIRECTORY)
        list(APPEND _pc_libs_private "-L${_yyjson_libdir} -lyyjson")
        get_target_property(_dirs yyjson::yyjson INTERFACE_INCLUDE_DIRECTORIES)
        foreach(_dir IN LISTS _dirs)
            string(APPEND _pc_cflags " -I${_dir}")
        endforeach()
    endif()
elseif(FREEDV_BACKEND_YYJSON_FROM STREQUAL "PKGCONFIG")
    string(APPEND FREEDV_BACKEND_CONFIG_DEPS "
if(NOT TARGET PkgConfig::YYJSON)
    find_dependency(PkgConfig)
    pkg_check_modules(YYJSON REQUIRED IMPORTED_TARGET yyjson)
endif()
")
    list(APPEND _pc_requires yyjson)
else()
    list(APPEND _pc_libs_private -lfdv_yyjson)
endif()
if(NOT DISABLE_TLS_SUPPORT)
    string(APPEND FREEDV_BACKEND_CONFIG_DEPS "\nfind_dependency(OpenSSL)\n")
    list(APPEND _pc_requires openssl)
endif()

configure_package_config_file(
    ${PROJECT_SOURCE_DIR}/cmake/FreeDVBackendConfig.cmake.in
    ${PROJECT_BINARY_DIR}/freedv-backend-config.cmake
    INSTALL_DESTINATION ${FREEDV_BACKEND_CMAKE_DIR})
# A new major version is an API break.
write_basic_package_version_file(
    ${PROJECT_BINARY_DIR}/freedv-backend-config-version.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)
install(FILES
        ${PROJECT_BINARY_DIR}/freedv-backend-config.cmake
        ${PROJECT_BINARY_DIR}/freedv-backend-config-version.cmake
    DESTINATION ${FREEDV_BACKEND_CMAKE_DIR})
install(EXPORT FreeDVBackendTargets
    NAMESPACE FreeDVBackend::
    DESTINATION ${FREEDV_BACKEND_CMAKE_DIR})

#
# pkg-config. Static libraries need everything they use on the link line,
# so it's all in Libs/Requires then; shared ones only their own.
#
set(_pc_libs "-lfdv_reporting -lfdv_audio_pipeline -lfdv_util -lfdv_os_wrapper")
# (The libraries built here are looked for first, ahead of any of the
# system's of the same name.)
set(_pc_libdirs "-L\${libdir}")
if(_bundled OR NOT FREEDV_BACKEND_USE_SYSTEM_YYJSON)
    set(_pc_libdirs "-L\${libdir}/freedv-backend -L\${libdir}")
endif()
list(JOIN _pc_libs_private " " _pc_libs_private)
set(_pc_system_libs "")
if(CMAKE_THREAD_LIBS_INIT)
    string(APPEND _pc_system_libs " ${CMAKE_THREAD_LIBS_INIT}")
endif()
if(TARGET fdv_util)
    get_target_property(_util_links fdv_util INTERFACE_LINK_LIBRARIES)
    if("atomic" IN_LIST _util_links)
        string(APPEND _pc_system_libs " -latomic")
    endif()
endif()
if(APPLE)
    string(APPEND _pc_system_libs " -framework AppKit -framework CoreGraphics -framework CoreFoundation -framework AVFoundation")
endif()
list(JOIN _pc_requires ", " _pc_requires)
set(FREEDV_BACKEND_PC_CFLAGS "-I\${includedir}/freedv-backend -I\${includedir}/freedv-backend/util -I\${includedir}/freedv-backend/pipeline -I\${includedir}/freedv-backend/reporting -I\${includedir}/freedv-backend/3rdparty -DULOG_ASYNC -DULOG_HAVE_TIME -DULOG_NO_COLOR -D_WEBSOCKETPP_CPP11_THREAD_${_pc_cflags}")
if(NOT DISABLE_TLS_SUPPORT)
    string(APPEND FREEDV_BACKEND_PC_CFLAGS " -DENABLE_TLS_SUPPORT -DENABLE_TLS_SUPPORT_WITH_OPENSSL")
endif()
if(FREEDV_BACKEND_SHARED)
    set(FREEDV_BACKEND_PC_REQUIRES "Requires: rade\nRequires.private: ${_pc_requires}")
    set(FREEDV_BACKEND_PC_LIBS "Libs: ${_pc_libdirs} ${_pc_libs}\nLibs.private: ${_pc_libs_private}${_pc_system_libs}")
else()
    set(FREEDV_BACKEND_PC_REQUIRES "Requires: ${_pc_requires}")
    set(FREEDV_BACKEND_PC_LIBS "Libs: ${_pc_libdirs} ${_pc_libs} ${_pc_libs_private}${_pc_system_libs}")
endif()
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}")
    set(FREEDV_BACKEND_PC_LIBDIR "${CMAKE_INSTALL_LIBDIR}")
else()
    set(FREEDV_BACKEND_PC_LIBDIR "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
endif()
if(IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
    set(FREEDV_BACKEND_PC_INCLUDEDIR "${CMAKE_INSTALL_INCLUDEDIR}")
else()
    set(FREEDV_BACKEND_PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
endif()
configure_file(${PROJECT_SOURCE_DIR}/cmake/freedv-backend.pc.in ${PROJECT_BINARY_DIR}/freedv-backend.pc @ONLY)
install(FILES ${PROJECT_BINARY_DIR}/freedv-backend.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

install(FILES ${PROJECT_SOURCE_DIR}/LICENSE ${PROJECT_SOURCE_DIR}/README.md
    DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(DIRECTORY ${PROJECT_SOURCE_DIR}/LICENSES
    DESTINATION ${CMAKE_INSTALL_DOCDIR})
