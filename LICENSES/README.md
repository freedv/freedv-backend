# Licenses

Unless its header says otherwise, a file in this repository is licensed under
the BSD 2-Clause License in [LICENSE](../LICENSE). The exceptions:

| Files | License | Text |
|-------|---------|------|
| `src/util/Win32COMPointer.h` ([Kenny Kerr's COM smart pointer](https://learn.microsoft.com/en-us/archive/msdn-magazine/2015/february/windows-with-c-com-smart-pointers-revisited), modified) | LGPL-2.1-only, as its header says | [LGPL-2.1.txt](LGPL-2.1.txt) |
| `src/util/ulog_logger.h`, `src/util/websocketpp_config.h` (derived from websocketpp's basic logger and `core_client` config) | BSD 2-Clause, with websocketpp's BSD-3-Clause for the parts derived from it | [websocketpp.txt](websocketpp.txt) |
| `src/3rdparty/websocketpp` ([websocketpp](https://github.com/zaphoyd/websocketpp) 0.8.2, with `cmake/patches/websocketpp-0.8.2-cpp20.patch` applied), including the base64, SHA-1, MD5 and UTF-8 validation code it bundles | BSD-3-Clause; the code it bundles under the permissive licenses given with it | [websocketpp.txt](websocketpp.txt) |
| `src/3rdparty/yyjson` ([yyjson](https://github.com/ibireme/yyjson) 0.12.0) | MIT | [yyjson.txt](yyjson.txt) |
| `src/util/logging/ulog.c`, `src/util/logging/ulog.h` ([microlog](https://github.com/an-dr/microlog) 6.0.0, modified) | MIT | [microlog.txt](microlog.txt) |
| `src/util/timespec.c`, `src/util/timespec.h` (by Daniel Collins et al.) | Public domain | (in the files) |

Dependencies that are built along with the backend unless installed ones are
used (see "Packaging" in [README.md](../README.md)) keep their own licenses:
rade_c (BSD 2-Clause, with Opus under BSD 3-Clause), FreeDV's fork of RNNoise
(BSD 3-Clause), libebur128 (MIT), libsamplerate (BSD 2-Clause) and LibreSSL
(ISC, OpenSSL and SSLeay licenses).
