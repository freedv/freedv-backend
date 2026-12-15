//=========================================================================
// Name:            Semaphore.cpp
// Purpose:         Implements a semaphore.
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

#include <sstream>

#include "Semaphore.h"
#include "logging/ulog.h"

#if defined(__linux__)
#include "../util/timespec.h"
#endif // defined(__linux__)

Semaphore::Semaphore()
{
#if defined(_WIN32)
    sem_ = CreateSemaphore(nullptr, 0, 1, nullptr);
    if (sem_ == nullptr)
    {
        std::stringstream ss;
        ss << "Could not create semaphore (err = " << GetLastError() << ")";
        log_error(ss.str().c_str());
    }
#elif defined(__APPLE__)
    sem_ = dispatch_semaphore_create(0);
    if (sem_ == nullptr)
    {
        log_error("Could not set up semaphore");
    }
#else
    valid_ = sem_init(&sem_, 0, 0) == 0;
    if (!valid_)
    {
        log_error("Could not set up semaphore (errno = %d)", errno);
    }
#endif // defined(_WIN32) || defined(__APPLE__)
}

Semaphore::~Semaphore()
{
#if defined(_WIN32)
    if (sem_ != nullptr)
    {
        auto tmpSem = sem_;
        sem_ = nullptr;
        ReleaseSemaphore(tmpSem, 1, nullptr);
        CloseHandle(tmpSem);
    }
#elif defined(__APPLE__)
    if (sem_ != nullptr)
    {
        dispatch_semaphore_signal(sem_);
        dispatch_release(sem_);
    }
#else
    if (valid_)
    {
        sem_post(&sem_);
        sem_destroy(&sem_);
    }
#endif // defined(_WIN32) || defined(__APPLE__)
}

void Semaphore::signal() FREEDV_NONBLOCKING
{
    FREEDV_BEGIN_VERIFIED_SAFE

#if defined(_WIN32)
    if (sem_ != nullptr)
    {
        ReleaseSemaphore(sem_, 1, nullptr);
    }
#elif defined(__APPLE__)
    if (sem_ != nullptr)
    {
        dispatch_semaphore_signal(sem_);
    }
#else
    if (valid_)
    {
        sem_post(&sem_);
    }
#endif // defined(_WIN32) || defined(__APPLE__)

    FREEDV_END_VERIFIED_SAFE
}

void Semaphore::waitFor(int timeMilliseconds)
{
#if defined(_WIN32)
    DWORD result = WaitForSingleObject(sem_, timeMilliseconds);
    if (result != WAIT_TIMEOUT && result != WAIT_OBJECT_0)
    {
        std::stringstream ss;
        ss << "Could not wait on semaphore (err = " << GetLastError() << ")";
        log_error(ss.str().c_str());
    }
#elif defined(__APPLE__)
    // In 64 bits: as an int, anything over about 2.1 s overflows.
    const int64_t MS_TO_NS = 1000000;
    if (sem_ != nullptr)
    {
        dispatch_semaphore_wait(sem_, dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeMilliseconds * MS_TO_NS));
    }
#else
    struct timespec ts;
    if (!valid_ || clock_gettime(CLOCK_MONOTONIC, &ts) == -1)
    {
        return;
    }

    // Skip wait if we spent too much time last time
    ts = timespec_add(ts, timespec_from_ms(timeMilliseconds));
    int rv = 0;
    while ((rv = sem_clockwait(&sem_, CLOCK_MONOTONIC, &ts)) == -1 && errno == EINTR)
    {
        // empty
    }
    if (rv == -1 && errno != ETIMEDOUT)
    {
        log_error("Could not wait on semaphore (errno = %d)", errno);
    }
#endif // defined(_WIN32) || defined(__APPLE__)
}

void Semaphore::wait()
{
#if defined(_WIN32)
    DWORD result = WaitForSingleObject(sem_, INFINITE);
    if (result != WAIT_TIMEOUT && result != WAIT_OBJECT_0)
    {
        std::stringstream ss;
        ss << "Could not wait on semaphore (err = " << GetLastError() << ")";
        log_error(ss.str().c_str());
    }
#elif defined(__APPLE__)
    if (sem_ != nullptr)
    {
        dispatch_semaphore_wait(sem_, DISPATCH_TIME_FOREVER);
    }
#else
    if (!valid_)
    {
        return;
    }

    // A signal handler running on this thread interrupts the wait without
    // the semaphore having been signalled: keep waiting.
    int rv = 0;
    while ((rv = sem_wait(&sem_)) == -1 && errno == EINTR)
    {
        // empty
    }
    if (rv == -1)
    {
        log_error("Could not wait on semaphore (errno = %d)", errno);
    }
#endif // defined(_WIN32) || defined(__APPLE__)
}
