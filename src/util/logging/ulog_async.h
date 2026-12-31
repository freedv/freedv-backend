//=========================================================================
// Name:            ulog_async.h
// Purpose:         Real-time-safe front end for ulog. Lets log_*() calls be
//                  issued from any thread -- audio/real-time threads included --
//                  without allocating memory, taking locks, or touching stdio
//                  on the calling thread. Messages are captured into a
//                  lock-free ring and rendered/emitted later on a dedicated
//                  consumer thread.
//
//                  Nothing needs to be called to turn this on. When ULOG_ASYNC
//                  is defined the consumer thread starts automatically before
//                  main() and stops at process exit, and every log_*() call
//                  from every thread is routed through it. The functions below
//                  are for diagnostics, tests, and deliberate early shutdown
//                  only.
//
// Authors:         Mooneer Salem
// License:
//
//  All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions
// are met:
//
// - Redistributions of source code must retain the above copyright
// notice, this list of conditions and the following disclaimer.
//
// - Redistributions in binary form must reproduce the above copyright
// notice, this list of conditions and the following disclaimer in the
// documentation and/or other materials provided with the distribution.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
// ``AS IS'' AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
// LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
// OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
// EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
// PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
// LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
// NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
//=========================================================================

#ifndef ULOG_ASYNC_H
#define ULOG_ASYNC_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief True when ulog_log() should hand the calling thread's log calls to
///        the async ring rather than format them inline.
///
/// True once the consumer thread is running (which it is, automatically, for
/// essentially all of the process lifetime) and the caller is not the consumer
/// thread itself. Used internally by ulog_log(); real-time safe (one atomic
/// load plus a thread-local read). Applications do not normally need this.
bool ulog_async_is_active(void);

/// @brief Starts the async logging consumer thread.
///
/// Called automatically from a static constructor before main(); applications
/// never need to call it. Idempotent. Exposed only for tests and for code that
/// deliberately stops and later restarts async logging.
void ulog_async_start(void);

/// @brief Stops the async logging consumer thread after draining the ring.
///
/// Called automatically at process exit; applications never need to call it.
/// Idempotent. Call it explicitly only for an early, deterministic shutdown --
/// for example just before tearing down a custom ulog lock. After it returns,
/// log_*() falls back to synchronous logging until ulog_async_start() runs
/// again.
void ulog_async_stop(void);

/// @brief Blocks (briefly, non-real-time) until the ring has been drained.
///
/// Optional. Useful before reading log output in tests, or immediately before a
/// hard shutdown. No-op if the consumer is not running.
void ulog_async_flush(void);

/// @brief Number of log records dropped because the ring was full (or because
///        the consumer was not running). Monotonic.
unsigned long ulog_async_dropped_count(void);

/// @brief Captures one log record for later rendering on the consumer thread.
///
/// Real-time safe: no allocation, no locks, no stdio. The format string
/// pointer is stored as-is (it must have static lifetime, which is true for
/// every string literal passed to log_*()). Integer/floating arguments are
/// copied by value; string (%s) arguments are copied inline up to an internal
/// cap. Actual printf-style formatting happens later on the consumer thread.
///
/// Unsupported in the captured format string (the record is still emitted,
/// but truncated at the offending conversion): %n, %*/%.* dynamic width or
/// precision, positional (%1$) specifiers, and wide-character %ls/%lc.
///
/// @param level   - ulog level (LOG_TRACE .. LOG_FATAL)
/// @param file    - source file (static lifetime, e.g. __FILE_NAME__)
/// @param line    - source line
/// @param fmt     - printf-style format string (static lifetime)
/// @param args    - argument list matching fmt
void ulog_async_enqueue(int level, const char *file, int line,
                        const char *fmt, va_list args);

#ifdef __cplusplus
}
#endif

#endif // ULOG_ASYNC_H
