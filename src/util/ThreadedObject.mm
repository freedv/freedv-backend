//=========================================================================
// Name:            ThreadedObject.mm
// Purpose:         macOS-specific implementation of ThreadedObject using GCD.
//
// Authors:         Mooneer Salem
// License:
//
//  All rights reserved.
//
//  This library is free software; you can redistribute it and/or modify
//  it under the terms of the GNU Lesser General Public License version 2.1,
//  as published by the Free Software Foundation.  This library is
//  distributed in the hope that it will be useful, but WITHOUT ANY
//  WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
//  License for more details.
//
//  You should have received a copy of the GNU Lesser General Public License
//  along with this library; if not, see <http://www.gnu.org/licenses/>.
//
//=========================================================================

#include <chrono>
#include <cassert>

#include "logging/ulog.h"
#include "ThreadedObject.h"

using namespace std::chrono_literals;

ThreadedObject::ThreadedObject(std::string name, ThreadedObject* parent)
    : parent_(parent)
    , name_(std::move(name))
    , suppressEnqueue_(false)
{
    dispatch_queue_t parentQueue;
    
    if (parent_ != nullptr)
    {
        parentQueue = parent_->queue_;
    }
    else
    {
        parentQueue = dispatch_get_global_queue(QOS_CLASS_UTILITY, 0);
    }
    
    queue_ = dispatch_queue_create_with_target(nullptr, DISPATCH_QUEUE_SERIAL, parentQueue);
    assert(queue_ != nil);
    
    numQueued_.store(0, std::memory_order_relaxed);
}

ThreadedObject::~ThreadedObject()
{
    // Wait for anything pending to finish executing.
    waitForAllTasksComplete_();

    // Refuse tasks from here on: the queue is about to be released.
    // waitForAllTasksComplete_() lifts the suppression when it returns, so that
    // a base class destructor can still queue its own teardown after a derived
    // one's wait; nothing may be queued once this destructor is running, though.
    suppressEnqueue_.store(true, std::memory_order_relaxed);

    // Release GCD objects
    dispatch_release(queue_);
}

void ThreadedObject::enqueue_(std::function<void()> fn, int) // NOLINT
{
    if (suppressEnqueue_.load(std::memory_order_relaxed))
    {
        // The caller is left holding a future that will never resolve, so say
        // why rather than dropping the task without a trace.
        log_warn("ThreadedObject %s: dropping a task queued while its queue is "
                 "being waited on or destroyed", name_.c_str());
        return;
    }

    // Nothing to run (calling it would throw), as the other implementation
    // skips.
    if (!fn) return;

    // note: timeout not implemented
    numQueued_.fetch_add(1, std::memory_order_relaxed);
    dispatch_async(queue_, ^() {
        fn();
        // Release, paired with the acquire in waitForAllTasksComplete_(): a
        // caller that sees the count reach 0 must also see everything the
        // task did, and nothing it does next (such as destroying this
        // object) may race with the task or with this decrement.
        numQueued_.fetch_sub(1, std::memory_order_release);
    });
}

void ThreadedObject::waitForAllTasksComplete_()
{
    suppressEnqueue_.store(true, std::memory_order_relaxed);

    // We wait forever here instead of 250ms as with the non-macOS implementation
    // since we don't have a way to just clear out the queued events in the dispatch
    // queue after the timeout.
    while (numQueued_.load(std::memory_order_acquire) > 0)
    {
        std::this_thread::sleep_for(10ms);
    }

    suppressEnqueue_.store(false, std::memory_order_relaxed);
}
