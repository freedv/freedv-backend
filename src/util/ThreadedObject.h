//=========================================================================
// Name:            ThreadedObject.h
// Purpose:         Wrapper to allow class to execute in its own thread.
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

#ifndef THREADED_OBJECT_H
#define THREADED_OBJECT_H

#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#endif // defined(__APPLE__)

#include <thread>
#include <mutex>
#include <condition_variable>
#include <deque>
#include <functional>
#include <atomic>
#include <string>

class ThreadedObject
{
public:
    virtual ~ThreadedObject();

protected:
    ThreadedObject(std::string name, ThreadedObject* parent = nullptr);
    
    // Enqueues some code to run on a different thread.
    // @param timeoutMilliseconds Timeout to wait for lock. Note: if we can't get a lock within the timeout, the function doesn't run!
    void enqueue_(std::function<void()> fn, int timeoutMilliseconds = 0);
    
    // Waits for all queued tasks to complete. New tasks are refused while it
    // waits and accepted again once it returns, so a base class destructor can
    // still queue (and wait for) its own teardown after a derived destructor
    // has waited. A destructor that has to keep other threads from queueing
    // work after its wait must stop them at the source (see
    // TcpConnectionHandler::stopReconnecting_()). A refused task is dropped
    // with a warning, since the caller is left holding a future that never
    // resolves.
    void waitForAllTasksComplete_();
private:
    ThreadedObject* parent_;
    std::string name_;
    // Control flag only. The task payload travels through eventQueueMutex_
    // (below) or GCD's dispatch_async, so relaxed ordering is sufficient here.
    std::atomic<bool> suppressEnqueue_;

#if defined(__APPLE__)
    dispatch_queue_t queue_;
    // Tasks queued and not yet finished (dispatch groups don't fully seem to
    // wait). It's what waitForAllTasksComplete_() waits on, so it's the only
    // thing ordering a task's work before the caller's next step: each task
    // decrements it with release, and the wait reads it with acquire.
    std::atomic<int> numQueued_;
#else
    std::atomic<bool> isDestroying_;
    std::atomic<bool> taskCurrentlyExecuting_;
    std::thread objectThread_;
    std::deque<std::function<void()> > eventQueue_;
    std::recursive_mutex eventQueueMutex_;
    std::condition_variable_any eventQueueCV_;

    void eventLoop_();
#endif // defined(__APPLE__)
};

#endif // THREADED_OBJECT_H
