# A program using an installed backend through its CMake package (see the
# "package" CI job; main.cpp is built through pkg-config there too).
cmake_minimum_required(VERSION 3.16)
project(freedv_backend_install_test CXX)
set(CMAKE_CXX_STANDARD 20)
find_package(freedv-backend 2 REQUIRED)
add_executable(install_test main.cpp)
target_link_libraries(install_test PRIVATE FreeDVBackend::fdv_audio_pipeline FreeDVBackend::fdv_reporting)
