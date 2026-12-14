# Header-only/small dependencies the libraries' own headers use: yyjson and
# websocketpp, from the system or from the copies in 3rdparty/.
# FREEDV_BACKEND_YYJSON and FREEDV_BACKEND_WEBSOCKETPP are the targets to
# link for them.
include(CheckCXXSourceCompiles)
include(CMakePushCheckState)

if(FREEDV_BACKEND_USE_SYSTEM_YYJSON)
    # yyjson's own CMake package, or else its pkg-config file. (Its package
    # has no version file before 0.9, so the version's checked in its header.)
    find_package(yyjson CONFIG QUIET)
    if(yyjson_FOUND)
        get_target_property(_yyjson_include_dirs yyjson::yyjson INTERFACE_INCLUDE_DIRECTORIES)
        find_file(FREEDV_BACKEND_YYJSON_HEADER yyjson.h PATHS ${_yyjson_include_dirs} NO_DEFAULT_PATH)
        if(FREEDV_BACKEND_YYJSON_HEADER)
            file(STRINGS "${FREEDV_BACKEND_YYJSON_HEADER}" _yyjson_version_hex REGEX "#define YYJSON_VERSION_HEX")
            string(REGEX MATCH "0x[0-9A-Fa-f]+" _yyjson_version_hex "${_yyjson_version_hex}")
            if(_yyjson_version_hex AND _yyjson_version_hex LESS 0x000800)
                message(FATAL_ERROR "yyjson ${_yyjson_version_hex} (${FREEDV_BACKEND_YYJSON_HEADER}) is too old: 0.8 or later is needed.")
            endif()
        endif()
        message(STATUS "Using installed yyjson (${yyjson_DIR})")
        # (Global: installing writes its location into the pkg-config file.)
        set_target_properties(yyjson::yyjson PROPERTIES IMPORTED_GLOBAL TRUE)
        set(FREEDV_BACKEND_YYJSON yyjson::yyjson)
        set(FREEDV_BACKEND_YYJSON_FROM CMAKE CACHE INTERNAL "")
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(YYJSON REQUIRED IMPORTED_TARGET GLOBAL "yyjson >= 0.8")
        message(STATUS "Using installed yyjson ${YYJSON_VERSION} (pkg-config)")
        set(FREEDV_BACKEND_YYJSON PkgConfig::YYJSON)
        set(FREEDV_BACKEND_YYJSON_FROM PKGCONFIG CACHE INTERNAL "")
    endif()
else()
    set(FREEDV_BACKEND_YYJSON yyjson)
    set(FREEDV_BACKEND_YYJSON_FROM BUNDLED CACHE INTERNAL "")
endif()

if(FREEDV_BACKEND_USE_SYSTEM_WEBSOCKETPP)
    # Header-only. Its 0.8.2 release names constructors and destructors with
    # template arguments, which C++20 (this is built as C++20) doesn't allow:
    # GCC 11-13 reject it, later compilers warn. The fixes are in
    # cmake/patches/websocketpp-0.8.2-cpp20.patch (as the copy in 3rdparty/
    # has); this checks that the copy found compiles.
    find_path(WEBSOCKETPP_INCLUDE_DIR websocketpp/version.hpp)
    if(NOT WEBSOCKETPP_INCLUDE_DIR)
        message(FATAL_ERROR "websocketpp wasn't found: install its headers, or pass -DFREEDV_BACKEND_USE_SYSTEM_WEBSOCKETPP=0.")
    endif()
    cmake_push_check_state(RESET)
    set(CMAKE_REQUIRED_QUIET ON)
    set(CMAKE_REQUIRED_INCLUDES ${WEBSOCKETPP_INCLUDE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/util)
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_CXX20_STANDARD_COMPILE_OPTION}")
    set(CMAKE_REQUIRED_DEFINITIONS -DULOG_ASYNC -D_WEBSOCKETPP_CPP11_THREAD_)
    # (Compiled only: linking would need the backend's own ulog.)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    check_cxx_source_compiles("
#include \"websocketpp_config.h\"
#include <websocketpp/client.hpp>
int main() { websocketpp::client<websocketpp::config::custom_config> client; return 0; }"
        FREEDV_BACKEND_WEBSOCKETPP_USABLE)
    unset(CMAKE_TRY_COMPILE_TARGET_TYPE)
    cmake_pop_check_state()
    if(NOT FREEDV_BACKEND_WEBSOCKETPP_USABLE)
        message(FATAL_ERROR "The websocketpp in ${WEBSOCKETPP_INCLUDE_DIR} doesn't compile as C++20 with this compiler: it needs cmake/patches/websocketpp-0.8.2-cpp20.patch applied (or pass -DFREEDV_BACKEND_USE_SYSTEM_WEBSOCKETPP=0).")
    endif()
    message(STATUS "Using installed websocketpp (${WEBSOCKETPP_INCLUDE_DIR})")
    freedv_backend_system_dep(websocketpp INCLUDE_DIRS ${WEBSOCKETPP_INCLUDE_DIR})
    set(FREEDV_BACKEND_WEBSOCKETPP FreeDVBackend::websocketpp)
else()
    set(FREEDV_BACKEND_WEBSOCKETPP fdv_websocketpp)
endif()

add_subdirectory(3rdparty)
add_subdirectory(os)
add_subdirectory(util)
add_subdirectory(pipeline)
add_subdirectory(reporting)
