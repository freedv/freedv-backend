add_library(fdv_reporting ${FREEDV_BACKEND_LIBRARY_TYPE}
    pskreporter.cpp
    pskreporter.h
    FreeDVReporter.cpp
    FreeDVReporter.h
    CsvReporter.cpp
    CsvReporter.h
    UdpReporter.cpp
    UdpReporter.h
)
freedv_backend_library_properties(fdv_reporting)

# Included as e.g. "FreeDVReporter.h".
target_include_directories(fdv_reporting PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/freedv-backend/reporting>)

# (FreeDVReporter.h includes yyjson's header and util's; ENABLE_TLS_SUPPORT
# comes with fdv_util.)
target_link_libraries(fdv_reporting PUBLIC ${FREEDV_BACKEND_YYJSON} fdv_util fdv_os_wrapper)

if(BUILD_BACKEND_UNITTESTS)
macro(DefineUnitTest utName)
    add_executable(${utName} test/${utName}.cpp)
    target_link_libraries(${utName} PRIVATE fdv_reporting fdv_util fdv_os_wrapper)
    target_include_directories(${utName} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)

    add_test(NAME reporting_${utName} COMMAND ${CMAKE_CURRENT_BINARY_DIR}/${utName})
    # Fail a hung test instead of letting it run until CI gives up.
    set_tests_properties(reporting_${utName} PROPERTIES TIMEOUT 600)
endmacro()

DefineUnitTest(CsvReporterTest)
DefineUnitTest(UdpReporterTest)
DefineUnitTest(PskReporterTest)
DefineUnitTest(FreeDVReporterTest)
DefineUnitTest(FreeDVReporterTrafficTest)
endif(BUILD_BACKEND_UNITTESTS)
