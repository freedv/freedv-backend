add_library(fdv_audio_pipeline ${FREEDV_BACKEND_LIBRARY_TYPE}
    AudioPipeline.cpp
    BandwidthExpandStep.cpp
    EitherOrStep.cpp
    IPipelineStep.cpp
    LevelAdjustStep.cpp
    AgcStep.cpp
    LinkStep.cpp
    MinimalRealTimeHelper.cpp
    MinimalTxRxThread.cpp
    MuteStep.cpp
    RADEReceiveStep.cpp
    RADEFeatureExpander.cpp
    RADETransmitStep.cpp
    ResampleStep.cpp
    RNNoiseStep.cpp
    TapStep.cpp
    ToneInterfererStep.cpp
    rade_text.cpp
    rade_text_v1.cpp
    rade_bwe_data.c
    ldpc_encode.cpp
    ldpc_decode.cpp
    pipeline_tx_globals.cpp
    pipeline_ut_globals.cpp
)
freedv_backend_library_properties(fdv_audio_pipeline)

# Included as e.g. "RADETransmitStep.h". (Its headers include util's as
# "../util/...", which works as installed too: see InstallFreeDVBackend.cmake.)
target_include_directories(fdv_audio_pipeline PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/freedv-backend/pipeline>)
target_include_directories(fdv_audio_pipeline PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

# librade, RNNoise and libsamplerate are in this library's headers;
# libebur128 only in its sources.
target_link_libraries(fdv_audio_pipeline
    PUBLIC rade::rade FreeDVBackend::rnnoise FreeDVBackend::samplerate fdv_util fdv_os_wrapper
    PRIVATE FreeDVBackend::ebur128)

if(BUILD_BACKEND_UNITTESTS)
# Real speech, for the tests that need it (see test/SpeechSample.h): rade_c's
# wav/all.wav unless FREEDV_BACKEND_TEST_SPEECH_WAV says otherwise. Without
# it (an installed librade and no FREEDV_BACKEND_TEST_SPEECH_WAV), those
# tests aren't built.
set(RADE_SPEECH_WAV "${FREEDV_BACKEND_TEST_SPEECH_WAV}")
if(NOT RADE_SPEECH_WAV)
    message(STATUS "No FREEDV_BACKEND_TEST_SPEECH_WAV: skipping the tests that need speech")
endif()

macro(DefineUnitTest utName)
    add_executable(${utName} test/${utName}.cpp)
    target_link_libraries(${utName} PRIVATE fdv_audio_pipeline fdv_util FreeDVBackend::samplerate)
    target_include_directories(${utName} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)

    add_test(NAME pipeline_${utName} COMMAND ${CMAKE_CURRENT_BINARY_DIR}/${utName})
    # Fail a hung test instead of letting it run until CI gives up.
    set_tests_properties(pipeline_${utName} PROPERTIES TIMEOUT 600)

    set_target_properties(
        ${utName}
        PROPERTIES BUILD_RPATH "${CMAKE_BUILD_RPATH};${rade_BINARY_DIR}/src")
endmacro()

DefineUnitTest(AgcStepTest)
DefineUnitTest(AudioPipelineTest)
DefineUnitTest(EitherOrTest)
DefineUnitTest(LevelAdjustTest)
DefineUnitTest(ResampleTest)
DefineUnitTest(TapTest)
DefineUnitTest(BandwidthExpandStepTest)
if(RADE_SPEECH_WAV)
DefineUnitTest(RNNoiseStepTest)
target_compile_definitions(RNNoiseStepTest PRIVATE SPEECH_WAV_PATH="${RADE_SPEECH_WAV}")
endif(RADE_SPEECH_WAV)
DefineUnitTest(PipelineResetTest)
DefineUnitTest(LinkStepTest)
DefineUnitTest(MuteStepTest)
DefineUnitTest(ToneInterfererTest)
DefineUnitTest(MinimalRealTimeHelperTest)

DefineUnitTest(ldpc_decode)
DefineUnitTest(ldpc_encode)

DefineUnitTest(RadeTextTest)
target_link_libraries(RadeTextTest PRIVATE rade::rade FreeDVBackend::samplerate)

DefineUnitTest(RadeTextUnitTest)

DefineUnitTest(RadeTextV1Test)
target_link_libraries(RadeTextV1Test PRIVATE rade::rade FreeDVBackend::samplerate)

DefineUnitTest(RadeTextV1UnitTest)

# Monte Carlo evaluation of rade_text receive combining (not run by ctest;
# see test/RadeTextSim.cpp). Compiles rade_text.cpp directly and always
# optimizes since the simulation is too slow to be useful at -O0.
add_executable(RadeTextSim test/RadeTextSim.cpp rade_text.cpp)
target_compile_options(RadeTextSim PRIVATE -O2)
find_package(Threads REQUIRED)
target_link_libraries(RadeTextSim PRIVATE fdv_util Threads::Threads)
target_include_directories(RadeTextSim PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)

# Time-to-decode of rade_text callsigns through the real RADE V2 modem and a
# simulated HF channel (not run by ctest; see test/RadeTextOtaSim.cpp).
# Linked like RadeTextTest: fdv_audio_pipeline must come first, otherwise
# configuring a clean tree fails because the rade IMPORTED target's include
# directory doesn't exist until build_rade has run.
add_executable(RadeTextOtaSim test/RadeTextOtaSim.cpp)
target_compile_options(RadeTextOtaSim PRIVATE -O2)
target_link_libraries(RadeTextOtaSim PRIVATE fdv_audio_pipeline fdv_util rade::rade)
target_include_directories(RadeTextOtaSim PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/..)
set_target_properties(RadeTextOtaSim PROPERTIES BUILD_RPATH "${CMAKE_BUILD_RPATH};${rade_BINARY_DIR}/src")

DefineUnitTest(RADEFeatureExpanderTest)
target_link_libraries(RADEFeatureExpanderTest PRIVATE rade::rade)

DefineUnitTest(RadeStepResetTest)
target_link_libraries(RadeStepResetTest PRIVATE rade::rade FreeDVBackend::samplerate)
if(RADE_SPEECH_WAV)
DefineUnitTest(RadeLoopbackTest)
target_link_libraries(RadeLoopbackTest PRIVATE rade::rade FreeDVBackend::samplerate)
target_compile_definitions(RadeLoopbackTest PRIVATE SPEECH_WAV_PATH="${RADE_SPEECH_WAV}")
endif(RADE_SPEECH_WAV)

# ---------------------------------------------------------------------------
# MinimalTxRxThreadTest – end-to-end TX→RX pipeline quality check via loss.py
#
# Requires Python3 with numpy and torch installed.  Set RADAE_PYTHON_EXECUTABLE
# on the cmake command line to override the auto-detected interpreter, e.g.:
#   cmake -DRADAE_PYTHON_EXECUTABLE=/path/to/venv/bin/python3 ..
# ---------------------------------------------------------------------------
set(RADAE_PYTHON_EXECUTABLE "" CACHE STRING
    "Python3 interpreter (with numpy/torch) for MinimalTxRxThreadTest. Auto-detected if empty.")

if(CMAKE_CROSSCOMPILING)
    # The test runs Python on the build host against the test's output, so it
    # can only run where it's built.
    set(RADAE_PYTHON_EXECUTABLE "")
elseif(NOT RADAE_PYTHON_EXECUTABLE)
    # Try the system Python3 first
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND)
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" -c "import numpy, torch"
            RESULT_VARIABLE _PYTHON_DEPS_OK
            OUTPUT_QUIET ERROR_QUIET)
        if(_PYTHON_DEPS_OK EQUAL 0)
            set(RADAE_PYTHON_EXECUTABLE "${Python3_EXECUTABLE}")
        endif()
    endif()
endif()

if(NOT RADAE_PYTHON_EXECUTABLE AND NOT CMAKE_CROSSCOMPILING)
    # Fall back to common virtual-environment locations
    foreach(_PY_CANDIDATE
        "$ENV{HOME}/radae/radae-venv/bin/python3"
        "${CMAKE_BINARY_DIR}/radae-venv/bin/python3"
        "/opt/homebrew/bin/python3"
        "/usr/local/bin/python3")
        if(EXISTS "${_PY_CANDIDATE}")
            execute_process(
                COMMAND "${_PY_CANDIDATE}" -c "import numpy, torch"
                RESULT_VARIABLE _PY_OK
                OUTPUT_QUIET ERROR_QUIET)
            if(_PY_OK EQUAL 0)
                set(RADAE_PYTHON_EXECUTABLE "${_PY_CANDIDATE}")
                break()
            endif()
        endif()
    endforeach()
endif()

if(RADE_SPEECH_WAV)
DefineUnitTest(MinimalTxRxThreadOversTest)
target_link_libraries(MinimalTxRxThreadOversTest PRIVATE rade::rade FreeDVBackend::samplerate)
target_compile_definitions(MinimalTxRxThreadOversTest PRIVATE SPEECH_WAV_PATH="${RADE_SPEECH_WAV}")

# Runs with or without Python; with it, radae's loss.py also scores the
# received speech.
DefineUnitTest(MinimalTxRxThreadTest)
target_link_libraries(MinimalTxRxThreadTest PRIVATE rade::rade FreeDVBackend::samplerate)
target_compile_definitions(MinimalTxRxThreadTest PRIVATE SPEECH_WAV_PATH="${RADE_SPEECH_WAV}")

if(RADAE_PYTHON_EXECUTABLE)
    message(STATUS "MinimalTxRxThreadTest: using Python at ${RADAE_PYTHON_EXECUTABLE}")

    # Populate Python RADE scripts. Only loss.py (which compares two feature
    # files) is used, so pin a known-good commit rather than tracking main,
    # where an unrelated change could break the test.
    # RADAE_URL: a local radae checkout or archive, to run the test without
    # downloading it.
    set(RADAE_URL "https://github.com/drowe67/radae/archive/89220e28fcc25138c0e038849e653dba30ec2dd6.zip" CACHE STRING "radae checkout or archive for MinimalTxRxThreadTest's loss.py")
    include(ExternalProject)
    ExternalProject_Add(
        rade_python
	URL ${RADAE_URL}
	CONFIGURE_COMMAND ""
	BUILD_COMMAND ""
	INSTALL_COMMAND "")
    ExternalProject_Get_Property(rade_python SOURCE_DIR)

    add_dependencies(MinimalTxRxThreadTest rade_python) # the test runs loss.py from it
    target_compile_definitions(MinimalTxRxThreadTest PRIVATE
	    RADE_SRC_DIR="${SOURCE_DIR}"
        PYTHON_EXECUTABLE="${RADAE_PYTHON_EXECUTABLE}")
else()
    message(STATUS "MinimalTxRxThreadTest: no suitable Python3 found -- loss.py scoring will be skipped")
endif()

# Allow up to 1 hour: 42 rate combinations (RADE NN inference on CPU can be
# significantly slower than real-time).
set_tests_properties(pipeline_MinimalTxRxThreadTest PROPERTIES TIMEOUT 3600)

endif(RADE_SPEECH_WAV)

# The rade_text suite is 31 decodes-plus-combining cases; under TSan on macOS
# it needed 556s at 80 slip runs and blew the macro's 600s cap at 96. macOS
# ASan needs 224s for the same binary, so it's the sanitizer's slowdown, not a
# hang.
set_tests_properties(pipeline_RadeTextUnitTest PROPERTIES TIMEOUT 1200)

endif(BUILD_BACKEND_UNITTESTS)
