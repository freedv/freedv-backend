//=========================================================================
// Name:            ThreadedTimer.h
// Purpose:         Timer object with minimal dependencies.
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

#ifndef THREADED_TIMER_H
#define THREADED_TIMER_H

#include <thread>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <queue>
#include <chrono>
#include <functional>
#include <atomic>

class ThreadedTimer
{
public:
    using TimerCallbackFn = std::function<void(ThreadedTimer&)>;
    
    ThreadedTimer();
    ThreadedTimer(int milliseconds, TimerCallbackFn fn, bool repeat);
    virtual ~ThreadedTimer();

    void setTimeout(int milliseconds);
    void setCallback(TimerCallbackFn fn);
    void setRepeat(bool repeat);
    
    void start();
    void stop();
    void restart();
    
    bool isRunning();

private:
    // A single thread that fires every ThreadedTimer. All scheduling state
    // (the queue and each timer's nextFireTime_/scheduledIntervalMs_/
    // scheduledRepeat_) is only touched under mutex_, so the server never
    // dereferences a timer that's been unregistered.
    class TimerServer
    {
    public:
        TimerServer();
        virtual ~TimerServer();

        void registerTimer(ThreadedTimer* timer, int intervalMs, bool repeat);

        // Removes the timer and, unless called from the timer thread (i.e.
        // from a timer callback), waits for any callback of it that's
        // currently running, so the timer can be destroyed safely afterwards.
        void unregisterTimer(ThreadedTimer* timer);

    private:
        struct FireTimeComparator
        {
            inline bool operator()(const ThreadedTimer* lhs, const ThreadedTimer* rhs) const
            {
                return lhs->nextFireTime_ > rhs->nextFireTime_;
            }
        };

        std::mutex mutex_;
        // Shutdown flag; timerQueue_ is guarded by mutex_ and the final barrier is
        // objectThread_.join(), so relaxed ordering is enough.
        std::atomic<bool> isDestroying_;
        std::thread objectThread_;
        std::condition_variable timerCV_;
        std::condition_variable firingDoneCV_;
        ThreadedTimer* firingTimer_; // timer whose callback is running, guarded by mutex_
        std::vector<ThreadedTimer*> timerQueue_; // min-heap on nextFireTime_, guarded by mutex_

        void removeLocked_(ThreadedTimer* timer);
        void eventLoop_();
    };

    // "Is this timer currently scheduled" state, for isRunning(). Relaxed
    // ordering is enough; scheduling itself is guarded by the server's mutex_.
    std::atomic<bool> isRunning_;

    // Guarded by TheTimerServer_.mutex_.
    std::chrono::time_point<std::chrono::steady_clock> nextFireTime_;
    int scheduledIntervalMs_ = 0;
    bool scheduledRepeat_ = false;

    void fire_();

    static TimerServer TheTimerServer_;

    // Guards the timer's configuration (fn_, repeat_, timeoutMilliseconds_).
    std::mutex timerMutex_;
    
    TimerCallbackFn fn_;
    bool repeat_;
    int timeoutMilliseconds_;
};

#endif // THREADED_TIMER_H
