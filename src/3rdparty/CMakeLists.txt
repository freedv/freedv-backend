# Installed (with install rules on) under include/freedv-backend/3rdparty,
# which is where the installed libraries' headers find them.

if(NOT FREEDV_BACKEND_USE_SYSTEM_YYJSON)
    add_subdirectory(yyjson)
endif()

if(NOT FREEDV_BACKEND_USE_SYSTEM_WEBSOCKETPP)
    # websocketpp 0.8.2 with fixes for C++20 and MinGW (see
    # cmake/patches/websocketpp-0.8.2-cpp20.patch). Header-only.
    add_library(fdv_websocketpp INTERFACE)
    target_include_directories(fdv_websocketpp INTERFACE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/freedv-backend/3rdparty>)
endif()
