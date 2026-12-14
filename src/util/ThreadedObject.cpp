//=========================================================================
// Name:            ThreadedObject.cpp
// Purpose:         Wrapper to allow class to execute in its own thread.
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
#include "../os/os_interface.h"
#include "logging/ulog.h"
#include "ThreadedObject.h"

using namespace std::chrono_literals;

ThreadedObject::ThreadedObject(std::string name, ThreadedObject* parent)
    : parent_(parent)
    , name_(std::move(name))
    , suppressEnqueue_(false)
    , isDestroying_(false)
    , taskCurrentlyExecuting_(false)
{
    // Instantiate thread here rather than the initializer since otherwise
    // we might not be able to guarantee that the mutex is initialized first.
    if (parent_ == nullptr)
    {
        objectThread_ = std::thread(std::bind(&ThreadedObject::eventLoop_, this));
    }
}

ThreadedObject::~ThreadedObject()
{
    if (objectThread_.joinable())
    {
        waitForAllTasksComplete_();
        
        // Clear all remaining items from the event queue before ending the thread.
        // This helps make sure we don't accidentally execute code when this object
        // is no longer alive.
        {
            std::unique_lock<std::recursive_mutex> lk(eventQueueMutex_);

            // Refuse tasks from here on. waitForAllTasksComplete_() lifts the
            // suppression when it returns, so that a base class destructor can
            // still queue its own teardown after a derived one's wait. Nothing
            // may be queued once this destructor is running, though.
            suppressEnqueue_.store(true, std::memory_order_relaxed);
            eventQueue_.clear();
            isDestroying_.store(true, std::memory_order_relaxed);
            eventQueueCV_.notify_one();
        }

        objectThread_.join();
    }
}

void ThreadedObject::enqueue_(std::function<void()> fn, int timeoutMilliseconds)
{
    if (suppressEnqueue_.load(std::memory_order_relaxed))
    {
        // The caller is left holding a future that will never resolve, so say
        // why rather than dropping the task without a trace.
        log_warn("ThreadedObject %s: dropping a task queued while its queue is "
                 "being waited on or destroyed", name_.c_str());
        return;
    }

    if (parent_ != nullptr)
    {
        parent_->enqueue_(std::move(fn), timeoutMilliseconds);
    }
    else
    {
        std::unique_lock<std::recursive_mutex> lk(eventQueueMutex_, std::defer_lock_t());

        if (timeoutMilliseconds == 0)
        {
            lk.lock();
        }
        else
        {
            auto beginTime = std::chrono::high_resolution_clock::now();
            auto endTime = std::chrono::high_resolution_clock::now();
            bool locked = false;

            do
            {
                if (lk.try_lock())
                {
                    locked = true;
                    break;
                }
                std::this_thread::sleep_for(1ms);
                endTime = std::chrono::high_resolution_clock::now();
            } while ((endTime - beginTime) < std::chrono::milliseconds(timeoutMilliseconds));
        
            if (!locked)
            {
                // could not lock, so we're not bothering to enqueue.
                return;
            }
        }

        eventQueue_.push_back(std::move(fn));
        lk.unlock();

        eventQueueCV_.notify_one();
    }
}

void ThreadedObject::eventLoop_()
{
#if defined(__APPLE__)
    // Downgrade thread QoS to Utility to avoid thread contention issues.
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY,0);
#endif // defined(__APPLE__)

    SetThreadName(name_);

    while (!isDestroying_.load(std::memory_order_relaxed))
    {
        std::function<void()> fn;
        
        int count = 0;

        do
        {
            {
                std::unique_lock<std::recursive_mutex> lk(eventQueueMutex_);

                count = eventQueue_.size();
                if (count == 0 && !isDestroying_.load(std::memory_order_relaxed))
                {
                    eventQueueCV_.wait(lk, [&]() {
                        return isDestroying_.load(std::memory_order_relaxed) || eventQueue_.size() > 0;
                    });
                    
                    count = eventQueue_.size();
                }

                if (isDestroying_.load(std::memory_order_relaxed) || count == 0)
                {
                    break;
                }
                
                fn = eventQueue_[0];
                eventQueue_.pop_front();

                // Mark the task as running in the same critical section that
                // dequeues it. Otherwise waitForAllTasksComplete_() can see an
                // empty queue *and* nothing running in between, return, and
                // let the object be destroyed under the task.
                taskCurrentlyExecuting_.store(true, std::memory_order_relaxed);
            }
        
            if (!isDestroying_.load(std::memory_order_relaxed) && fn)
            {
                fn();
            }

            {
                std::unique_lock<std::recursive_mutex> lk(eventQueueMutex_);
                taskCurrentlyExecuting_.store(false, std::memory_order_relaxed);
            }

            count--;
        } while (!isDestroying_.load(std::memory_order_relaxed) && count > 0);
    }
}

void ThreadedObject::waitForAllTasksComplete_()
{
    // A task waiting for its own object's queue would wait on itself forever;
    // nothing else can run on this thread until it returns anyway.
    if (std::this_thread::get_id() == objectThread_.get_id())
    {
        return;
    }

    std::unique_lock<std::recursive_mutex> lk(eventQueueMutex_);
    suppressEnqueue_.store(true, std::memory_order_relaxed);

    // Wait until nothing is queued or running. Both are read under
    // eventQueueMutex_, which eventLoop_() holds whenever it changes either.
    // Like the macOS implementation, there's no timeout: returning while a
    // task is still running lets the caller destroy the object under it.
    auto start = std::chrono::steady_clock::now();
    bool warned = false;
    while (eventQueue_.size() > 0 || taskCurrentlyExecuting_.load(std::memory_order_relaxed))
    {
        lk.unlock();
        std::this_thread::sleep_for(1ms);
        if (!warned && std::chrono::steady_clock::now() - start > 2s)
        {
            log_warn("%s: still waiting for queued tasks to finish", name_.c_str());
            warned = true;
        }
        lk.lock();
    }

    suppressEnqueue_.store(false, std::memory_order_relaxed);
}
