# freedv-backend

This repository contains a series of libraries used by other FreeDV repositories (such as [freedv-integrations](https://github.com/freedv/freedv-integrations)) to support various functions:

1. RADE encode and decode.
2. Audio processing (e.g. resampling, AGC and RNNoise, among other actions).
3. FreeDV Reporter/PSK Reporter handling (TCP/IP, callsign encoding/decoding in RADE transmissions)

It can be used as part of another project's build, e.g. as a Git submodule (or with CMake's `FetchContent`, as freedv-gui does):

```sh
project/src$ git submodule add https://github.com/freedv/freedv-backend backend
...

# inside src/CMakeLists.txt
add_subdirectory(backend)
```

with required libraries linked in as needed.

## Compiling standalone

This project can be compiled standalone by running `cmake`:

```sh
mkdir build
cd build
cmake ..
make
```

To enable unit tests, you can pass `-DBUILD_BACKEND_UNITTESTS=1` to `cmake`:

```sh
cmake -DBUILD_BACKEND_UNITTESTS=1 ..
make
ctest -V
```

It's highly recommended to also set up a Python venv so that the "loss" tests can be executed
(see [RADE README](https://github.com/drowe67/radae/blob/main/README.md#verifying-rade-integration)):

```sh
python3 -m venv rade-venv
. ./rade-venv/bin/activate
pip install torch matplotlib
mkdir build
cd build
cmake -DRADAE_PYTHON_EXECUTABLE=$(pwd)/../rade-venv/bin/python3 -DBUILD_BACKEND_UNITTESTS=1 ..
make
ctest -V
```

Tests take some time. A good result ends like this:

```
100% tests passed, 0 tests failed out of 10

Total Test time (real) = 198.79 sec
```

TLS support (mainly for FreeDV Reporter) is enabled by default, but can be disabled (i.e. for platforms that can't do TLS) by passing `-DDISABLE_TLS_SUPPORT=1` to `cmake`.
Additionally, LibreSSL can be statically linked instead of the system's copy of OpenSSL by passing in `-DUSE_STATIC_LIBRESSL=1`.

## Packaging

Built on its own, the backend has install rules (`cmake --install`, or `make install`; `DESTDIR` works as usual):

* The libraries: `libfdv_audio_pipeline`, `libfdv_reporting`, `libfdv_util` and `libfdv_os_wrapper`. Static by default; pass `-DFREEDV_BACKEND_SHARED=1` (or `-DBUILD_SHARED_LIBS=1`) for shared libraries, versioned `2.0.0` with soname `libfdv_*.so.2`.
* Their headers, under `include/freedv-backend`, laid out as in `src/`.
* A CMake package: `find_package(freedv-backend 2)`, giving the targets `FreeDVBackend::fdv_audio_pipeline`, `FreeDVBackend::fdv_reporting`, `FreeDVBackend::fdv_util` and `FreeDVBackend::fdv_os_wrapper`, which bring their include directories, dependencies and the compile definitions their headers depend on. A project that includes the backend's source instead (`add_subdirectory()` or `FetchContent`) has the same `FreeDVBackend::` names, plus `FreeDVBackend::rnnoise`, `FreeDVBackend::samplerate` and `rade::rade` for the dependencies.
* A pkg-config file, `freedv-backend.pc`, with the same.
* The license texts (`LICENSE`, `LICENSES/`).

Install rules are off by default when the backend is part of another project's build; `-DFREEDV_BACKEND_INSTALL=1` turns them on.

### Dependencies

By default, dependencies that aren't found on the system are downloaded and built along with the backend. For a distribution package, pass `-DFREEDV_BACKEND_SYSTEM_DEPS=1`: every dependency must then be installed, nothing is downloaded, and a missing one is an error.

| Dependency | Installed copy | Otherwise |
|------------|----------------|-----------|
| [rade_c](https://github.com/freedv/rade_c) (librade, API 2.5 or later) | `find_package(rade)` (rade_c's own package), with `FREEDV_BACKEND_USE_SYSTEM_RADE` | Built from GitHub at a pinned commit, or from `RADE_C_URL` (a local checkout or tarball); it downloads Opus unless given `RADE_OPUS_URL`. Installed along with the backend. |
| [RNNoise](https://github.com/xiph/rnnoise) | pkg-config `rnnoise`, with `FREEDV_BACKEND_USE_SYSTEM_RNNOISE`. Upstream's works; [FreeDV's fork](https://github.com/freedv/rnnoise) is faster on AArch64 | FreeDV's fork, from GitHub or `RNNOISE_URL` (autotools needed) |
| [yyjson](https://github.com/ibireme/yyjson) 0.8 or later | `find_package(yyjson)` or pkg-config `yyjson`, with `FREEDV_BACKEND_USE_SYSTEM_YYJSON` | The copy in `src/3rdparty` (installed as `libfdv_yyjson`) |
| [websocketpp](https://github.com/zaphoyd/websocketpp) | Its headers, with `FREEDV_BACKEND_USE_SYSTEM_WEBSOCKETPP`. Release 0.8.2 isn't valid C++20, which GCC 11–13 reject (later compilers warn): `cmake/patches/websocketpp-0.8.2-cpp20.patch` fixes it. Configuring checks that it compiles | The (patched) copy in `src/3rdparty` |
| [libebur128](https://github.com/jiixyj/libebur128) | Found automatically | Built from GitHub, or `EBUR128_URL`; `-DUSE_STATIC_EBUR128=1` forces this |
| [libsamplerate](https://github.com/libsndfile/libsamplerate) | Found automatically | Built from GitHub (with a speed-up for mono, `cmake/patches/libsamplerate-sinc-mono-perf.patch`), or `FETCHCONTENT_SOURCE_DIR_SAMPLERATE`; `-DUSE_STATIC_SAMPLERATE=1` forces this |
| OpenSSL (for FreeDV Reporter's TLS) | Found automatically | LibreSSL, built from source (`-DUSE_STATIC_LIBRESSL=1` forces this; there are no install rules then). `-DDISABLE_TLS_SUPPORT=1` leaves TLS out. |

To link a `rade_c` you've built yourself instead (e.g. to work on both together), pass both `-DRADE_C_SOURCE_DIR=<path to rade_c checkout>` and `-DRADE_C_BINARY_DIR=<path to that checkout's build directory>` to `cmake`. The referenced build must have been produced using the same CMake options this project would otherwise pass to `rade_c` (see `cmake/BuildRADE.cmake`).

Dependencies built here are built with this build's compiler flags (`CMAKE_C_FLAGS` etc., as a distribution's build sets them), and installed under `lib/freedv-backend` and `include/freedv-backend/3rdparty`, out of the way of the system's own copies.

For example:

```sh
cmake -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DFREEDV_BACKEND_SYSTEM_DEPS=1 -DFREEDV_BACKEND_SHARED=1 ..
make
make DESTDIR=$PWD/staging install
```

The tests (`-DBUILD_BACKEND_UNITTESTS=1`) don't need access to other machines either, except for `MinimalTxRxThreadTest`'s speech quality scoring, which downloads [radae](https://github.com/drowe67/radae) when Python with torch is found (`RADAE_URL` gives it a local copy). The tests that need speech use rade_c's `wav/all.wav`; with an installed librade, give them a WAV with `-DFREEDV_BACKEND_TEST_SPEECH_WAV=...` (otherwise they're skipped).

The networking tests (`util_TcpConnectionHandlerTest`, `util_UdpHandlerTest`, `util_SocketIoClientTest` and `reporting_FreeDVReporterTrafficTest`) talk to servers on loopback, but they need the machine to have a network interface besides loopback: the backend resolves addresses with `AI_ADDRCONFIG`, and with only loopback up, glibc then resolves nothing, not even `127.0.0.1`. Build environments with no network at all (e.g. mock, sbuild) should leave them out, e.g. `ctest -E 'TcpConnectionHandler|UdpHandler|SocketIoClient|FreeDVReporterTraffic'`.

## License

The backend is licensed under the BSD 2-Clause License, except for third-party code, which keeps its own license: see [LICENSES/README.md](LICENSES/README.md).

## Getting Support

Please create a GitHub issue if you find a problem with this repository.
