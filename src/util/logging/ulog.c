// *************************************************************************
//
// ulog v6.0.0 - A simple customizable logging library.
// https://github.com/an-dr/microlog
//
// *************************************************************************
//
// Original implementation by rxi: https://gitlab.com/rxi
// Modified by Andrei Gramakov: https://agramakov.me, mail@agramakov.me
//
// Copyright (c) 2024 Andrei Gramakov. All rights reserved.
//
// This file is licensed under the terms of the MIT license.
// For a copy, see: https://opensource.org/licenses/MIT
//
// *************************************************************************

#include "ulog.h"

#include <stdlib.h>
#include <assert.h>

#if FEATURE_TOPICS
#include <string.h>
#endif

#if defined(_WIN32)
#include "ulog_win32.h"
#endif // defined(_WIN32)

#ifdef ULOG_ASYNC
#include "ulog_async.h"
#endif

// ulog_set_level()/ulog_set_quiet()/ulog_set_lock()/ulog_set_prefix_fn() may be
// called from any thread (e.g. a settings UI) while the async consumer thread --
// and, with ULOG_ASYNC, every logging thread -- reads this configuration
// unlocked on the hot path. Make these fields atomic so those accesses are
// race-free. Relaxed ordering is enough: each is an independent knob, not a gate
// on other state.
#if defined(ULOG_ASYNC) && !defined(__STDC_NO_ATOMICS__)
#include <stdatomic.h>
typedef _Atomic int ulog_level_t;
#define ULOG_LEVEL_LOAD()   atomic_load_explicit(&ulog.level, memory_order_relaxed)
#define ULOG_LEVEL_STORE(v) atomic_store_explicit(&ulog.level, (v), memory_order_relaxed)
typedef _Atomic bool ulog_quiet_t;
#define ULOG_QUIET_LOAD()   atomic_load_explicit(&ulog.quiet, memory_order_relaxed)
#define ULOG_QUIET_STORE(v) atomic_store_explicit(&ulog.quiet, (v), memory_order_relaxed)
typedef _Atomic(ulog_LockFn) ulog_lockfn_t;
typedef _Atomic(void*) ulog_lockarg_t;
#define ULOG_LOCKFN_LOAD()  atomic_load_explicit(&ulog.lock_function, memory_order_acquire)
#define ULOG_LOCKFN_STORE(v) atomic_store_explicit(&ulog.lock_function, (v), memory_order_release)
#define ULOG_LOCKARG_LOAD() atomic_load_explicit(&ulog.lock_arg, memory_order_relaxed)
#define ULOG_LOCKARG_STORE(v) atomic_store_explicit(&ulog.lock_arg, (v), memory_order_relaxed)
#if FEATURE_CUSTOM_PREFIX
typedef _Atomic(ulog_PrefixFn) ulog_prefixfn_t;
#define ULOG_PREFIX_LOAD()  atomic_load_explicit(&ulog.update_prefix_function, memory_order_acquire)
#define ULOG_PREFIX_STORE(v) atomic_store_explicit(&ulog.update_prefix_function, (v), memory_order_release)
#endif
// Every atomic here must be lock-free, so that it's plain loads and stores (no
// libatomic lock, which the real-time threads that log mustn't take). Function
// pointers have no _LOCK_FREE macro of their own; on every target FreeDV builds
// for they're the size of an object pointer, which ATOMIC_POINTER_LOCK_FREE covers.
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "ulog's atomic level must be lock-free");
_Static_assert(ATOMIC_BOOL_LOCK_FREE == 2, "ulog's atomic quiet flag must be lock-free");
_Static_assert(ATOMIC_POINTER_LOCK_FREE == 2, "ulog's atomic hooks must be lock-free");
_Static_assert(sizeof(ulog_LockFn) == sizeof(void *), "ulog's lock hook must be pointer-sized to be lock-free");
#if FEATURE_CUSTOM_PREFIX
_Static_assert(sizeof(ulog_PrefixFn) == sizeof(void *), "ulog's prefix hook must be pointer-sized to be lock-free");
#endif
#else
typedef int ulog_level_t;
#define ULOG_LEVEL_LOAD()   (ulog.level)
#define ULOG_LEVEL_STORE(v) (ulog.level = (v))
typedef bool ulog_quiet_t;
#define ULOG_QUIET_LOAD()   (ulog.quiet)
#define ULOG_QUIET_STORE(v) (ulog.quiet = (v))
typedef ulog_LockFn ulog_lockfn_t;
typedef void* ulog_lockarg_t;
#define ULOG_LOCKFN_LOAD()  (ulog.lock_function)
#define ULOG_LOCKFN_STORE(v) (ulog.lock_function = (v))
#define ULOG_LOCKARG_LOAD() (ulog.lock_arg)
#define ULOG_LOCKARG_STORE(v) (ulog.lock_arg = (v))
#if FEATURE_CUSTOM_PREFIX
typedef ulog_PrefixFn ulog_prefixfn_t;
#define ULOG_PREFIX_LOAD()  (ulog.update_prefix_function)
#define ULOG_PREFIX_STORE(v) (ulog.update_prefix_function = (v))
#endif
#endif

#define ULOG_NEW_LINE_ON true
#define ULOG_NEW_LINE_OFF false
#define ULOG_COLOR_ON true
#define ULOG_COLOR_OFF false
#define ULOG_TIME_FULL true
#define ULOG_TIME_SHORT false

/* ============================================================================
   Main logger object
============================================================================ */

/// @brief Callback structure
///
typedef struct {
    ulog_LogFn function;  // Callback function
    void *arg;            // Any argument that will be passed to the event
    int level;            // Debug level
} Callback;


/// @brief Logger object
typedef struct {
    ulog_lockfn_t lock_function;  // Mutex function (atomic under ULOG_ASYNC)
    ulog_lockarg_t lock_arg;      // Mutex argument (atomic under ULOG_ASYNC)
    ulog_level_t level;           // Debug level (atomic under ULOG_ASYNC)
    ulog_quiet_t quiet;           // Quiet mode (atomic under ULOG_ASYNC)

#if FEATURE_EXTRA_OUTPUTS
    Callback callbacks[CFG_EXTRA_OUTPUTS];  // Extra callbacks
#endif

#if FEATURE_CUSTOM_PREFIX
    // The prefix text itself is rendered into a caller-owned buffer (see
    // write_formatted_message()); only the hook is shared state.
    ulog_prefixfn_t update_prefix_function;  // Custom prefix function
#endif

} ulog_t;

/// @brief Main logger object himself
static ulog_t ulog = {
        .lock_function   = NULL,
        .lock_arg        = NULL,
        .level           = LOG_TRACE,
        .quiet           = false,


#if FEATURE_EXTRA_OUTPUTS
        .callbacks = {{0}},
#endif


#if FEATURE_CUSTOM_PREFIX
        .update_prefix_function = NULL,
#endif

};

/* ============================================================================
   Prototypes
============================================================================ */

static void print_level(ulog_Event *ev, FILE *file);
static void print_message(ulog_Event *ev, FILE *file);
static void process_callback(ulog_Event *ev, Callback *cb);
static void write_formatted_message(ulog_Event *ev, FILE *file, bool full_time, bool color, bool new_line);

/* ============================================================================
   Feature: Color
============================================================================ */
#if FEATURE_COLOR

/// @brief Level colors
static const char *level_colors[] = {
        "\x1b[37m",  // TRACE : White #000
        "\x1b[36m",  // DEBUG : Cyan #0ff
        "\x1b[32m",  // INFO : Green #0f0
        "\x1b[33m",  // WARN : Yellow #ff0
        "\x1b[31m",  // ERROR : Red #f00
        "\x1b[35m"   // FATAL : Magenta #f0f
};

static void print_color_start(ulog_Event *ev, FILE *file) {
    (void) ev;
    fprintf(file, "%s", level_colors[ev->level]);  // color start
}

static void print_color_end(ulog_Event *ev, FILE *file) {
    (void) ev;
    fprintf(file, "\x1b[0m");  // color end
}

#endif  // FEATURE_COLOR

/* ============================================================================
   Feature: Time
============================================================================ */
#if FEATURE_TIME

static void print_time_sec(ulog_Event *ev, FILE *file) {
    char buf[9];
    buf[strftime(buf, sizeof(buf), "%H:%M:%S", ev->time)] = '\0';
    fprintf(file, "%s", buf);
}

#if FEATURE_EXTRA_OUTPUTS
static void print_time_full(ulog_Event *ev, FILE *file) {
    char buf[64];
    buf[strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", ev->time)] = '\0';
    fprintf(file, "%s", buf);
}
#endif  // FEATURE_EXTRA_OUTPUTS

#endif  // FEATURE_TIME

/* ============================================================================
   Feature: Custom Prefix
============================================================================ */
#if FEATURE_CUSTOM_PREFIX

void ulog_set_prefix_fn(ulog_PrefixFn function) {
    ULOG_PREFIX_STORE(function);
}

// `prefix` is storage the caller owns: it used to be one process-global buffer,
// which two threads rendering at once (the async consumer and a
// ulog_event_to_cstr() caller) wrote over each other.
static void print_prefix(ulog_Event *ev, FILE *file, char *prefix) {
    ulog_PrefixFn fn = ULOG_PREFIX_LOAD();
    if (fn) {
        fn(ev, prefix, CFG_CUSTOM_PREFIX_SIZE);
        fprintf(file, "%s", prefix);
    }
}

#endif  // FEATURE_CUSTOM_PREFIX

/* ============================================================================
   Feature: Extra Outputs
============================================================================ */
#if FEATURE_EXTRA_OUTPUTS

/// @brief Callback for file
/// @param ev - Event
/// @param arg - File pointer
static void callback_file(ulog_Event *ev, void *arg) {
    FILE *fp = (FILE *) arg;
    write_formatted_message(ev, fp, ULOG_TIME_FULL, ULOG_COLOR_OFF, ULOG_NEW_LINE_ON);
}

/// @brief Adds a callback
/// @param function - Callback function
/// @param arg - Optional argument that will be added to the event to be
///              processed by the callback
/// @param level - Debug level
int ulog_add_callback(ulog_LogFn function, void *arg, int level) {
    for (int i = 0; i < CFG_EXTRA_OUTPUTS; i++) {
        if (!ulog.callbacks[i].function) {
            ulog.callbacks[i] = (Callback){function, arg, level};
            return 0;
        }
    }
    return -1;
}

/// @brief Add file callback
int ulog_add_fp(FILE *fp, int level) {
    return ulog_add_callback(callback_file, fp, level);
}

/// @brief Processes the extra callbacks
/// @param ev - Event
static void log_to_extra_outputs(ulog_Event *ev) {
    // Processing the message for callbacks
    for (int i = 0; i < CFG_EXTRA_OUTPUTS && ulog.callbacks[i].function;
         i++) {
        process_callback(ev, &ulog.callbacks[i]);
    }
}

#endif  // FEATURE_EXTRA_OUTPUTS


/* ============================================================================
   Feature: Log Topics
============================================================================ */
#if FEATURE_TOPICS

typedef struct {
    int id;
    const char *name;
    bool enabled;

#if CFG_TOPICS_DINAMIC_ALLOC == true
    void *next;  // Pointer to the next topic pointer (Topic **)
#endif

} Topic;

static bool is_topic_enabled(int topic);
static int _ulog_enable_topic(int topic);
static int _ulog_disable_topic(int topic);
static Topic *_get_topic_begin(void);
static Topic *_get_topic_next(Topic *t);
static Topic *_get_topic_ptr(int topic);


static bool new_topic_enabled = false;

static void print_topic(ulog_Event *ev, FILE *file) {
    Topic *t = _get_topic_ptr(ev->topic);
    if (t && t->name) {
        fprintf(file, " [%s]", t->name);
    }
}

static int _ulog_enable_topic(int topic) {
    Topic *t = _get_topic_ptr(topic);
    if (t) {
        t->enabled = true;
        return 0;
    }
    return -1;
}

static int _ulog_disable_topic(int topic) {
    Topic *t = _get_topic_ptr(topic);
    if (t) {
        t->enabled = false;
        return 0;
    }
    return -1;
}

int ulog_enable_topic(const char *topic_name) {
    ulog_add_topic(topic_name, true);
    return _ulog_enable_topic(ulog_get_topic_id(topic_name));
}

int ulog_disable_topic(const char *topic_name) {
    ulog_add_topic(topic_name, false);
    return _ulog_disable_topic(ulog_get_topic_id(topic_name));
}

int ulog_enable_all_topics(void) {
    new_topic_enabled = true;
    for (Topic *t = _get_topic_begin(); t != NULL; t = _get_topic_next(t)) {
        t->enabled = true;
    }
    return 0;
}

int ulog_disable_all_topics(void) {
    new_topic_enabled = false;
    for (Topic *t = _get_topic_begin(); t != NULL; t = _get_topic_next(t)) {
        t->enabled = false;
    }
    return 0;
}

int ulog_get_topic_id(const char *topic_name) {
    for (Topic *t = _get_topic_begin(); t != NULL; t = _get_topic_next(t)) {
        if (t->name && strcmp(t->name, topic_name) == 0) {
            return t->id;
        }
    }
    return TOPIC_NOT_FOUND;
}

/// @brief Checks if the topic is enabled
/// @param topic - Topic ID or -1 if no topic
/// @return true if enabled or no topic, false otherwise
static bool is_topic_enabled(int topic) {
    if (topic < 0) {  // no topic, always allowed
        return true;
    }

    Topic *t = _get_topic_ptr(topic);
    if (t) {
        return t->enabled;
    }
    return false;
}

#endif  // FEATURE_TOPICS

/* ============================================================================
   Feature: Log Topics - Static Allocation
============================================================================ */
#if FEATURE_TOPICS && CFG_TOPICS_DINAMIC_ALLOC == false

static Topic topics[CFG_TOPICS_NUM] = {{0}};


static Topic *_get_topic_begin(void) {
    return topics;
}


static Topic *_get_topic_next(Topic *t) {
    if ((t >= topics) && (t < topics + CFG_TOPICS_NUM - 1)) {
        return t + 1;
    }
    return NULL;
}


static Topic *_get_topic_ptr(int topic) {
    if (topic < CFG_TOPICS_NUM) {
        return &topics[topic];
    }
    return NULL;
}

int ulog_add_topic(const char *topic_name, bool enable) {
    for (int i = 0; i < CFG_TOPICS_NUM; i++) {
        if (!topics[i].name) {
            topics[i].id      = i;
            topics[i].name    = topic_name;
            topics[i].enabled = enable;
            return i;
        }
    }
    return -1;
}
#endif  // FEATURE_TOPICS && CFG_TOPICS_DINAMIC_ALLOC == false


/* ============================================================================
   Feature: Log Topics - Dynamic Allocation
============================================================================ */

#if FEATURE_TOPICS && CFG_TOPICS_DINAMIC_ALLOC == true

#include <stdlib.h>

static Topic *topics = NULL;

static Topic *_get_topic_begin(void) {
    return topics;
}

static Topic *_get_topic_next(Topic *t) {
    return t->next;
}

static Topic *_get_topic_ptr(int topic) {
    for (Topic *t = _get_topic_begin(); t != NULL; t = _get_topic_next(t)) {
        if (t->id == topic) {
            return t;
        }
    }
    return NULL;
}

static void *_create_topic(int id, const char *topic_name, bool enable) {
    Topic *t = malloc(sizeof(Topic));
    if (t) {
        t->id      = id;
        t->name    = topic_name;
        t->enabled = enable;
        t->next    = NULL;
    }
    return t;
}

int ulog_add_topic(const char *topic_name, bool enable) {
    if (!topic_name) {
        return -1;
    }

    //if exists
    for (Topic *t = _get_topic_begin(); t != NULL; t = _get_topic_next(t)) {
        if (t->name && strcmp(t->name, topic_name) == 0) {
            return t->id;
        }
    }

    // If the beginning is empty
    if (!topics) {
        topics = (Topic *) _create_topic(0, topic_name, enable);
        if (topics) {
            return 0;
        }
        return -1;
    }

    // If the beginning is not empty
    int current_id = 0;
    Topic *t       = topics;
    while (t->next != NULL) {
        t = t->next;
        current_id++;
    }

    t->next = _create_topic(current_id + 1, topic_name, enable);
    if (t->next) {
        return current_id + 1;
    }
    return -1;
}

#endif  // FEATURE_TOPICS && CFG_TOPICS_DINAMIC_ALLOC == true

#if FEATURE_TOPICS


#endif  // FEATURE_TOPICS

/* ============================================================================
   Core Functionality: Thread Safety
============================================================================ */

// The hook plus its user data that one line is bracketed with. Captured once by
// lock() and handed to unlock(), so removing the hook (ulog_set_lock(NULL, ...))
// while a line is in flight cannot leave the caller's mutex half-taken.
typedef struct {
    ulog_LockFn fn;
    void *arg;
} ulog_LockPair;

/// @brief Locks if the function provided; the result must be passed to unlock()
static ulog_LockPair lock(void) {
    ulog_LockPair pair = { ULOG_LOCKFN_LOAD(), ULOG_LOCKARG_LOAD() };
    if (pair.fn) {
        pair.fn(true, pair.arg);
    }
    return pair;
}

/// @brief Unlocks with the hook lock() used
static void unlock(ulog_LockPair pair) {
    if (pair.fn) {
        pair.fn(false, pair.arg);
    }
}


/// @brief  Sets the lock function and user data
void ulog_set_lock(ulog_LockFn function, void *lock_arg) {
    // Each field is atomic, so reading one while another thread writes it is no
    // longer undefined. The pair still can't be swapped atomically. lock()
    // loads the hook (acquire) and then the argument, and the argument is
    // stored first here, so a thread that sees the new hook also sees the new
    // argument. But one that loads the hook just before this call can still
    // load the new argument, pairing the previous hook with this argument.
    // Callers therefore change only the hook while other threads may be
    // logging (keep lock_arg the same, or quiesce the log first).
    if (function != NULL) {
        ULOG_LOCKARG_STORE(lock_arg);
        ULOG_LOCKFN_STORE(function);
    } else {
        ULOG_LOCKFN_STORE(NULL);
        ULOG_LOCKARG_STORE(lock_arg);
    }
}


/* ============================================================================
   Core Functionality
============================================================================ */

/// @brief Level strings
static const char *level_strings[] = {
#if FEATURE_EMOJI_LEVELS
        "⚪", "🔵", "🟢", "🟡", "🔴", "💥"
#elif FEATURE_SHORT_LEVELS
        "T", "D", "I", "W", "E", "F"
#else
        "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"
#endif
};

static void write_formatted_message(ulog_Event *ev, FILE *file, bool full_time, bool color, bool new_line) {

#if FEATURE_COLOR
    if (color) {
        print_color_start(ev, file);
    }
#else
    (void) color;
#endif  // FEATURE_COLOR

#if FEATURE_TIME
    if (full_time) {
#if FEATURE_EXTRA_OUTPUTS
        print_time_full(ev, file);
#endif
    } else {
        print_time_sec(ev, file);
    }
#ifdef ULOG_ASYNC
    if (!ev->time_is_borrowed)
#endif
        free(ev->time);
#else
    (void) full_time;
#endif  // FEATURE_TIME

#if FEATURE_CUSTOM_PREFIX
    char prefix[CFG_CUSTOM_PREFIX_SIZE];
    print_prefix(ev, file, prefix);
#endif

#if FEATURE_TOPICS
    print_topic(ev, file);
#endif

    print_level(ev, file);

    print_message(ev, file);

#if FEATURE_COLOR
    if (color) {
        print_color_end(ev, file);
    }
#endif

    if (new_line) {
        fprintf(file, "\n");
    }
}


/// @brief Callback for stdout
/// @param ev
static void callback_stdout(ulog_Event *ev, void *arg) {
    FILE *fp = (FILE *) arg;
    write_formatted_message(ev, fp, ULOG_TIME_SHORT, ULOG_COLOR_ON, ULOG_NEW_LINE_ON);
}


int ulog_event_to_cstr(ulog_Event *ev, char *out, size_t out_size) {
    if (out_size == 0) {
        return -1;
    }
#if defined(_WIN32)
    FILE *mem = ulog_win32_temp_stream();
#else
    FILE *mem = fmemopen(out, out_size, "w");
#endif // defined(_WIN32)
    if (!mem) {
        return -1;
    }
    write_formatted_message(ev, mem, ULOG_TIME_SHORT, ULOG_COLOR_OFF, ULOG_NEW_LINE_OFF);
#if defined(_WIN32)
    {
        // Windows has no fmemopen(): the stream is a temporary file (see
        // ulog_win32.c), so copy the result out of it before closing it
        // (truncated, like fmemopen() would).
        long written = ftell(mem);
        size_t toCopy = written > 0 ? (size_t)written : 0;
        if (toCopy > out_size - 1) {
            toCopy = out_size - 1;
        }
        rewind(mem);
        toCopy = fread(out, 1, toCopy, mem);
        out[toCopy] = '\0';
    }
#endif // defined(_WIN32)
    fclose(mem);
    // fmemopen() doesn't guarantee a terminator when the output fills the
    // buffer (macOS leaves none), so make sure callers always get a C string.
    out[out_size - 1] = '\0';
    return 0;
}

/// @brief Processes the stdout callback
/// @param ev - Event
static void log_to_stdout(ulog_Event *ev) {
    if (!ULOG_QUIET_LOAD()) {
        // Built per call: the shared one used to be filled in lazily here, which
        // raced when two threads took the synchronous path at once. Its level is
        // LOG_TRACE, so process_callback() never filters.
        Callback cb = {callback_stdout, stderr, LOG_TRACE};
        process_callback(ev, &cb);
    }
}

/// @brief Logs the message
void ulog_log(int level, const char *file, int line, const char *topic, const char *message, ...) {

    if (level < ULOG_LEVEL_LOAD()) {
        return;
    }

#ifdef ULOG_ASYNC
    // Capture the call without formatting, locking or touching stdio; the async
    // consumer thread renders and emits it later. This applies to every thread
    // once the consumer is running -- it starts automatically before main() and
    // stops at process exit, so nothing needs to be called to enable it. The
    // consumer thread itself, plus the brief windows before start-up and after
    // shutdown, fall through to the synchronous path below.
    if (ulog_async_is_active()) {
        va_list async_args;
        va_start(async_args, message);
        ulog_async_enqueue(level, file, line, message, async_args);
        va_end(async_args);
        return;
    }
#endif

#if !FEATURE_TOPICS
    (void) topic;
#else
    int topic_id = -1;
    if (topic != NULL) {
        //Working with topics

        topic_id = ulog_get_topic_id(topic);
        if (topic_id == TOPIC_NOT_FOUND) {
#if CFG_TOPICS_DINAMIC_ALLOC == false
            return;  // Topic not found
#else
            // If no topic add a disabled one, so we can enable it later
            topic_id = ulog_add_topic(topic, new_topic_enabled);
#endif
        }

        // If the topic is disabled, we do not log
        if (!is_topic_enabled(topic_id)) {
            return;
        }
    }
#endif

    ulog_Event ev = {
            .message = message,
            .file    = file,
            .line    = line,
            .level   = level,
#if FEATURE_TOPICS
            .topic = topic_id,
#endif
    };

    va_start(ev.message_format_args, message);

    ulog_LockPair lk = lock();

    log_to_stdout(&ev);

#if FEATURE_EXTRA_OUTPUTS
    log_to_extra_outputs(&ev);
#endif

    unlock(lk);

    va_end(ev.message_format_args);
}

#ifdef ULOG_ASYNC
// Variadic shim so message_format_args is a genuine, va_start-initialised list.
// The already-rendered text is passed through as the single "%s" argument, so
// the normal output path (custom prefix, quiet, extra outputs, ...) is reused
// verbatim and any '%' in the text is printed literally.
static void emit_prerendered_(int level, const char *file, int line,
                              struct tm *tm_buf, ...) {
    ulog_Event ev = {
            .message = "%s",
            .file    = file,
            .line    = line,
            .level   = level,
#if FEATURE_TOPICS
            .topic = -1,
#endif
    };
#if FEATURE_TIME
    ev.time             = tm_buf;
    ev.time_is_borrowed = true;
#else
    (void) tm_buf;
#endif

    va_start(ev.message_format_args, tm_buf);

    ulog_LockPair lk = lock();

    log_to_stdout(&ev);

#if FEATURE_EXTRA_OUTPUTS
    log_to_extra_outputs(&ev);
#endif

    unlock(lk);

    va_end(ev.message_format_args);
}

void ulog_log_prerendered(int level, const char *file, int line,
                          long tv_sec, long tv_nsec, const char *rendered_msg) {
    (void) tv_nsec;

    if (level < ULOG_LEVEL_LOAD()) {
        return;
    }

#if FEATURE_TIME
    // Only the single async consumer thread calls this, so a function-local
    // static is safe and avoids the per-event malloc() in process_callback().
    static struct tm tm_buf;
    time_t t = (time_t) tv_sec;
#if defined(WIN32)
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    emit_prerendered_(level, file, line, &tm_buf, rendered_msg);
#else
    (void) tv_sec;
    emit_prerendered_(level, file, line, NULL, rendered_msg);
#endif
}
#endif // ULOG_ASYNC

static void print_level(ulog_Event *ev, FILE *file) {
    fprintf(file, " %-1s", level_strings[ev->level]);
}

/// @brief Prints the message
/// @param ev
/// @param file
static void print_message(ulog_Event *ev, FILE *file) {

#if FEATURE_FILE_STRING
    fprintf(file, " %s:%d: ", ev->file, ev->line);  // file and line
#endif

    vfprintf(file, ev->message, ev->message_format_args);  // message
}

/// @brief Processes the callback with the event
/// @param ev - Event
/// @param cb - Callback
static void process_callback(ulog_Event *ev, Callback *cb) {
    if (ev->level >= cb->level) {

#if FEATURE_TIME
        if (!ev->time) {
            time_t t = time(NULL);
            struct tm* buf = malloc(sizeof(struct tm));
            assert(buf != NULL);
            ev->time = buf;
#if defined(WIN32)
            localtime_s(buf, &t);
#else
            localtime_r(&t, buf);
#endif // defined(WIN32)
        }
#endif  // FEATURE_TIME

        cb->function(ev, cb->arg);
    }
}


//==================================================================
// Core Functionality: Logger configuration
//==================================================================

/// @brief Returns the string representation of the level
const char *ulog_get_level_string(int level) {
    return level_strings[level];
}

/// @brief Sets the debug level
void ulog_set_level(int level) {
    ULOG_LEVEL_STORE(level);
}


/// @brief Sets the quiet mode
void ulog_set_quiet(bool enable) {
    ULOG_QUIET_STORE(enable);
}
