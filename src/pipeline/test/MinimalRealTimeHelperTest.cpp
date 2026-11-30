//==========================================================================
// Name:            MinimalRealTimeHelperTest.cpp
//
// Purpose:         Checks that MinimalRealtimeHelper paces each calling thread
//                  on its own schedule.
//
// Authors:         Mooneer Salem
//
// All rights reserved.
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
// LIMITED TO THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
// A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER
// OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
// EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
// PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
// PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
// LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
// NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
//
//==========================================================================

#include "../MinimalRealTimeHelper.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace std::chrono;
using namespace std::chrono_literals;

static bool checkImpl_(bool ok, const char* expr, int line)
{
    if (!ok)
    {
        printf("\n    check failed at line %d: %s\n    ", line, expr);
    }
    return ok;
}

#define CHECK(expr) checkImpl_((expr), #expr, __LINE__)

// MinimalTxRxThread is handed the helper as a shared_ptr<IRealtimeHelper> and
// both of its workers call start/stopRealTimeWork() on it every loop pass (see
// MinimalTxRxThreadOversTest, which gives one helper to a TX and an RX thread).
// startTime_/extraTimeNs_ were plain members: the two workers read and wrote
// them concurrently, and each then paced itself against the other's deadline.
static bool testPacingStateIsPerThread()
{
    printf("Test 1 (each thread paces against its own start time): ");

    MinimalRealtimeHelper helper;

    // Seed extraTimeNs_ with a real value before the interleaved part, so the
    // worker's sleep decision depends only on startTime_.
    helper.startRealTimeWork();
    helper.stopRealTimeWork();

    // Smallest sleep the worker sees over several rounds: with shared state it is
    // ~20 ms every round (main's deadline is always 20 ms ahead of the moment it
    // releases the worker), so the minimum separates the two behaviours cleanly
    // from wake-up jitter.
    long shortestSleep = -1;

    for (int round = 0; round < 3; round++)
    {
        std::atomic<bool> workerStarted{false};
        std::atomic<bool> releaseWorker{false};
        std::atomic<long> workerSleepMs{-1};

        std::thread worker([&]() {
            helper.startRealTimeWork();                   // the worker's own window
            workerStarted.store(true, std::memory_order_release);
            while (!releaseWorker.load(std::memory_order_acquire)) std::this_thread::yield();

            auto before = steady_clock::now();
            helper.stopRealTimeWork();
            workerSleepMs.store(duration_cast<milliseconds>(steady_clock::now() - before).count());
        });

        while (!workerStarted.load(std::memory_order_acquire)) std::this_thread::yield();

        // Main opens its own window 50 ms after the worker opened its own, then
        // lets the worker close its. If startTime_ were shared, the worker would
        // sleep until *main's* start + 20 ms (~20 ms); with per-thread state the
        // worker's own window closed 50 ms ago, so it returns immediately.
        std::this_thread::sleep_for(50ms);
        helper.startRealTimeWork();
        releaseWorker.store(true, std::memory_order_release);

        worker.join();
        helper.stopRealTimeWork();

        long slept = workerSleepMs.load();
        if (shortestSleep < 0 || slept < shortestSleep) shortestSleep = slept;
    }

    bool result = CHECK(shortestSleep >= 0 && shortestSleep < 10);
    if (!result)
    {
        printf("[worker slept %ld ms] ", shortestSleep);
    }

    printf("%s\n", result ? "PASS" : "FAIL");
    return result;
}

// The same helper used the way MinimalTxRxThread's two workers use it: both
// calling start/stopRealTimeWork() in their own loops with nothing between them.
// No happens-before edge exists between the two threads' accesses to startTime_
// and extraTimeNs_, so -fsanitize=thread reports them.
static bool testTwoWorkersShareOneHelper()
{
    printf("Test 2 (two worker threads on one helper): ");

    MinimalRealtimeHelper helper;
    std::atomic<bool> go{false};

    auto loop = [&]() {
        while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
        for (int i = 0; i < 8; i++)
        {
            helper.startRealTimeWork();
            helper.stopRealTimeWork(true);
        }
    };

    std::thread a(loop);
    std::thread b(loop);
    go.store(true, std::memory_order_release);
    a.join();
    b.join();

    printf("PASS\n");
    return true;
}

int main()
{
    bool result = true;
    result &= testPacingStateIsPerThread();
    result &= testTwoWorkersShareOneHelper();
    return result ? 0 : -1;
}
