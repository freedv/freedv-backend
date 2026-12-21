# Builds libsamplerate here (target "samplerate", which freedv-gui links by
# name) as FreeDVBackend::samplerate. Only when there's no usable system copy
# (see ../CMakeLists.txt). FETCHCONTENT_SOURCE_DIR_SAMPLERATE builds it from a
# local checkout instead of downloading it.
set(SAMPLERATE_VERSION "0.2.2")

include(FetchContent)

# Pinned to a specific commit (rather than the floating "master" branch) because
# a local patch is applied below (see cmake/patches/libsamplerate-sinc-mono-perf.patch).
# A patch generated against one commit is not guaranteed to apply cleanly against
# whatever "master" happens to point to later, so the two need to move together:
# bumping this SHA means regenerating/re-verifying the patch against the new commit.
FetchContent_Declare(
    samplerate
    GIT_REPOSITORY https://github.com/libsndfile/libsamplerate.git
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   TRUE
    GIT_TAG        0844c208f683527c08ea8a80acc13b398aa9c8bf
    PATCH_COMMAND  ${CMAKE_COMMAND} -DPATCH_FILE=${CMAKE_CURRENT_LIST_DIR}/patches/libsamplerate-sinc-mono-perf.patch -P ${CMAKE_CURRENT_LIST_DIR}/patches/apply_if_needed.cmake
)

# In a function so that the settings for libsamplerate's build stay there,
# rather than being left in the cache for whatever includes this project.
function(freedv_backend_add_samplerate)
    # Taken as given by libsamplerate's option()s (and CTest's BUILD_TESTING)
    # rather than replaced with their defaults.
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    set(BUILD_TESTING OFF)
    set(LIBSAMPLERATE_EXAMPLES OFF)
    set(LIBSAMPLERATE_INSTALL OFF)
    # Always static: with FREEDV_BACKEND_SHARED it's linked into the backend's
    # libraries (built PIC for that).
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(samplerate)
endfunction()
freedv_backend_add_samplerate()

# Ensure that samplerate is built with optimizations, whatever the build type
# (it's in the real-time audio path). After the build type's flags, so this
# takes precedence over them, but debug info and the like are left alone.
target_compile_options(samplerate PRIVATE -O3)

FetchContent_GetProperties(samplerate)
target_include_directories(samplerate BEFORE PRIVATE ${samplerate_BINARY_DIR})

freedv_backend_bundled_dep(samplerate
    TARGET samplerate
    ARCHIVE $<TARGET_FILE:samplerate>
    HEADERS ${samplerate_SOURCE_DIR}/include/samplerate.h)
