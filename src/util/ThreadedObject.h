//=========================================================================
// Name:            ThreadedObject.h
// Purpose:         Wrapper to allow class to execute in its own thread.
//
// Authors:         Mooneer Salem
// License:
//
//  All rights reserved.
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 2.1,
//  as published by the Free Software Foundation.  This program is
//  distributed in the hope that it will be useful, but WITHOUT ANY
//  WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public
//  License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program; if not, see <http://www.gnu.org/licenses/>.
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
    
    // Waits for all queued tasks to complete, and latches enqueue_ on the way
    // in: after the first such wait returns, no task is accepted for the
    // object's remaining life. That is what keeps a derived destructor's drain
    // from being followed by a task running on the half-destroyed object.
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
