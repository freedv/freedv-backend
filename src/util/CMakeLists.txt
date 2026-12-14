if(WIN32)
    set(UTIL_WIN32_FILES logging/ulog_win32.c Win32COMObject.cpp)
endif(WIN32)

# (Used on every Unix bar macOS: see Semaphore.cpp.)
if(UNIX AND NOT APPLE)
    set(UTIL_UNIX_FILES timespec.c)
endif()

if(APPLE)
    set(THREADED_OBJECT_FILES ThreadedObject.mm)
else(APPLE)
    set(THREADED_OBJECT_FILES ThreadedObject.cpp)
endif(APPLE)

set(FDV_UTIL_SOURCES
    DiagnosticCsvLogger.cpp
    LoudnessMeter.cpp
    Semaphore.cpp
    SocketIoClient.cpp
    ${THREADED_OBJECT_FILES}
    ThreadedTimer.cpp
    TcpConnectionHandler.cpp
    UdpHandler.cpp
    logging/ulog.c
    logging/ulog_async.cpp
    ${UTIL_UNIX_FILES}
    ${UTIL_WIN32_FILES}
)

add_library(fdv_util ${FREEDV_BACKEND_LIBRARY_TYPE} ${FDV_UTIL_SOURCES})
freedv_backend_library_properties(fdv_util)

# Everything else about the library, in a macro so that the tests' static copy
# (see below) gets it too. (A macro, as FDV_OPENSSL_DEFINITIONS is used later.)
macro(fdv_util_settings tgt)
    # Included as e.g. "Semaphore.h" and "logging/ulog.h".
    target_include_directories(${tgt} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/freedv-backend/util>)

    # ulog's settings. ULOG_ASYNC changes ulog_Event's layout, so it must be seen
    # wherever ulog.h is, here and in every project using the backend: PUBLIC, so
    # that it reaches them (through the installed package too, and its pkg-config
    # file). The other two pick ulog's features, the same for everyone.
    target_compile_definitions(${tgt} PUBLIC ULOG_ASYNC ULOG_HAVE_TIME ULOG_NO_COLOR)

    # websocketpp (in this library's headers) only uses std::thread/std::mutex
    # with MinGW when told to; otherwise it wants Boost's. PUBLIC, as it must be
    # the same wherever websocketpp is included.
    target_compile_definitions(${tgt} PUBLIC _WEBSOCKETPP_CPP11_THREAD_)

    # Diagnostic-only CSV logging (AgcStep): see ENABLE_AUDIO_DIAG_LOGGING.
    if(ENABLE_AUDIO_DIAG_LOGGING)
        target_compile_definitions(${tgt} PRIVATE FREEDV_ENABLE_AUDIO_DIAG_LOGGING)
    endif(ENABLE_AUDIO_DIAG_LOGGING)

    find_package(Threads REQUIRED)

    # yyjson and websocketpp are in this library's headers (SocketIoClient.h);
    # libebur128 only in its sources.
    target_link_libraries(${tgt}
        PUBLIC ${FREEDV_BACKEND_YYJSON} ${FREEDV_BACKEND_WEBSOCKETPP} fdv_os_wrapper Threads::Threads
        PRIVATE FreeDVBackend::ebur128)
    if(WIN32)
        target_link_libraries(${tgt} PRIVATE iphlpapi)
    endif(WIN32)

    # Some toolchains turn std::atomic operations into libatomic calls rather
    # than inline code (e.g. clang with libstdc++ leaves is_lock_free() as a call
    # when not optimizing), so link libatomic when atomics don't link without it.
    include(CheckCXXSourceCompiles)
    include(CMakePushCheckState)
    set(FDV_ATOMIC_TEST_SOURCE "
    #include <atomic>
    #include <cstdint>
    std::atomic<int> i;
    std::atomic<std::int64_t> l;
    int main() { return (i.is_lock_free() && l.is_lock_free()) ? (int)++l : 0; }")
    check_cxx_source_compiles("${FDV_ATOMIC_TEST_SOURCE}" FDV_ATOMICS_WITHOUT_LIBATOMIC)
    if(NOT FDV_ATOMICS_WITHOUT_LIBATOMIC)
        cmake_push_check_state()
        list(APPEND CMAKE_REQUIRED_LIBRARIES atomic)
        check_cxx_source_compiles("${FDV_ATOMIC_TEST_SOURCE}" FDV_ATOMICS_WITH_LIBATOMIC)
        cmake_pop_check_state()
        if(FDV_ATOMICS_WITH_LIBATOMIC)
            target_link_libraries(${tgt} PUBLIC atomic)
        else(FDV_ATOMICS_WITH_LIBATOMIC)
            message(WARNING "std::atomic doesn't link with or without libatomic; the build may fail")
        endif(FDV_ATOMICS_WITH_LIBATOMIC)
    endif(NOT FDV_ATOMICS_WITHOUT_LIBATOMIC)

    if(NOT DISABLE_TLS_SUPPORT)
        target_compile_definitions(${tgt} PUBLIC ENABLE_TLS_SUPPORT)

        # (TcpConnectionHandler.h includes OpenSSL's/LibreSSL's headers.)
        if (OpenSSL_FOUND)
            target_link_libraries(${tgt} PUBLIC OpenSSL::SSL OpenSSL::Crypto)
            target_compile_definitions(${tgt} PUBLIC ENABLE_TLS_SUPPORT_WITH_OPENSSL)

            # OpenSSL deprecates certain symbols after 4.0, but the suggested
            # replacements don't exist in LibreSSL. This ensures we use the old
            # calls in that case.
            # (FindOpenSSL in CMake before 3.18 can't read OpenSSL 3's or
            # later's version, but its header says.)
            set(OpenSSL_VERSION_MAJOR "")
            if(OPENSSL_VERSION)
                string(REPLACE "." ";" OpenSSL_VERSION_COMPONENTS "${OPENSSL_VERSION}")
                list(GET OpenSSL_VERSION_COMPONENTS 0 OpenSSL_VERSION_MAJOR)
            elseif(EXISTS "${OPENSSL_INCLUDE_DIR}/openssl/opensslv.h")
                file(STRINGS "${OPENSSL_INCLUDE_DIR}/openssl/opensslv.h" OpenSSL_VERSION_MAJOR
                    REGEX "^# *define +OPENSSL_VERSION_MAJOR +[0-9]+")
                string(REGEX MATCH "[0-9]+$" OpenSSL_VERSION_MAJOR "${OpenSSL_VERSION_MAJOR}")
            endif()
            if (OpenSSL_VERSION_MAJOR GREATER 3)
                set(FDV_OPENSSL_DEFINITIONS OPENSSL_USE_VER_4_DEPRECATED_FNS)
                target_compile_definitions(${tgt} PRIVATE ${FDV_OPENSSL_DEFINITIONS})
            endif()
        else (OpenSSL_FOUND)
            target_link_libraries(${tgt} PUBLIC tls)
            target_include_directories(${tgt} PUBLIC $<BUILD_INTERFACE:${libressl_SOURCE_DIR}/include>)
        endif (OpenSSL_FOUND)

        if(WIN32)
            target_link_libraries(${tgt} PUBLIC crypt32 cryptui)
        endif(WIN32)
    endif(NOT DISABLE_TLS_SUPPORT)
endmacro()
fdv_util_settings(fdv_util)

if(BUILD_BACKEND_UNITTESTS)
# (A different library to link instead of fdv_util may follow the name.)
macro(DefineUnitTest utName)
    add_executable(${utName} test/${utName}.cpp)
    if(${ARGC} GREATER 1)
        target_link_libraries(${utName} PRIVATE ${ARGN})
    else()
        target_link_libraries(${utName} PRIVATE fdv_util)
    endif()

    add_test(NAME util_${utName} COMMAND ${CMAKE_CURRENT_BINARY_DIR}/${utName})
    # Fail a hung test instead of letting it run until CI gives up.
    set_tests_properties(util_${utName} PROPERTIES TIMEOUT 600)
endmacro()

DefineUnitTest(ThreadedTimerTest)
DefineUnitTest(GenericFIFOTest)
DefineUnitTest(UlogAsyncTest)
# -Wl,--wrap (below) only redirects calls made from what's linked into the
# test itself, not from a shared library's code: so when the libraries are
# shared, the two tests using it link a static copy of this one.
set(FDV_UTIL_FOR_WRAPPED_TESTS fdv_util)
if(UNIX AND NOT APPLE AND FREEDV_BACKEND_LIBRARY_TYPE STREQUAL "SHARED")
    add_library(fdv_util_wrapped STATIC EXCLUDE_FROM_ALL ${FDV_UTIL_SOURCES})
    fdv_util_settings(fdv_util_wrapped)
    set(FDV_UTIL_FOR_WRAPPED_TESTS fdv_util_wrapped)
endif()

DefineUnitTest(TcpConnectionHandlerTest ${FDV_UTIL_FOR_WRAPPED_TESTS})
DefineUnitTest(UdpHandlerTest)
DefineUnitTest(AudioSpinMutexTest)
DefineUnitTest(UlogConfigTest)
DefineUnitTest(ThreadedObjectTest)
DefineUnitTest(SemaphoreTest ${FDV_UTIL_FOR_WRAPPED_TESTS})
DefineUnitTest(EventHandlerTest)
DefineUnitTest(SocketIoClientTest)
target_compile_definitions(TcpConnectionHandlerTest PRIVATE ${FDV_OPENSSL_DEFINITIONS})

# Linux-only fault-injection shims (-Wl,--wrap) for the OS/library failure
# arms TcpConnectionHandlerTest and SemaphoreTest exercise. The __wrap_X
# definitions live in those test sources: each gate is armed for exactly one
# call by the test and every other call passes through to __real_X, so the
# behavior is opt-in per test. SSL_CTX_set_min_proto_version() is an OpenSSL
# macro around SSL_CTX_ctrl(), so SSL_CTX_ctrl is the symbol to wrap; and
# OpenSSL 4 renamed SSL_set1_host() to SSL_set1_dnsname(), so both names are
# wrapped and the arm in TcpConnectionHandlerTest fires on either version.
if(UNIX AND NOT APPLE)
    target_link_options(TcpConnectionHandlerTest PRIVATE
        -Wl,--wrap=connect
        -Wl,--wrap=fcntl
        -Wl,--wrap=getpeername
        -Wl,--wrap=getnameinfo
        -Wl,--wrap=SSL_CTX_new
        -Wl,--wrap=SSL_CTX_set_default_verify_paths
        -Wl,--wrap=SSL_CTX_ctrl
        -Wl,--wrap=SSL_set_fd
        -Wl,--wrap=SSL_set1_host
        -Wl,--wrap=SSL_set1_dnsname)
    target_link_options(SemaphoreTest PRIVATE
        -Wl,--wrap=sem_init
        -Wl,--wrap=sem_post
        -Wl,--wrap=sem_wait
        -Wl,--wrap=sem_destroy
        -Wl,--wrap=clock_gettime
        -Wl,--wrap=sem_clockwait)
endif()
endif(BUILD_BACKEND_UNITTESTS)

