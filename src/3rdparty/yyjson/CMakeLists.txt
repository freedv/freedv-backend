# yyjson 0.12.0. Always a static library, linked into (or alongside) the
# backend's: named libfdv_yyjson so that it can't be mistaken for, or
# replace, the system's libyyjson when installed.
add_library(yyjson STATIC yyjson.c)
set_target_properties(yyjson PROPERTIES OUTPUT_NAME fdv_yyjson)
target_include_directories(yyjson PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/freedv-backend/3rdparty>)

if (CMAKE_VERSION VERSION_GREATER_EQUAL "3.27")
set_source_files_properties(yyjson.c PROPERTIES
    SKIP_LINTING ON
)
endif (CMAKE_VERSION VERSION_GREATER_EQUAL "3.27")
