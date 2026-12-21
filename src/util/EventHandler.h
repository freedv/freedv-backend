//=========================================================================
// Name:            EventHandler.h
// Purpose:         List of functions that handle an event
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

#ifndef EVENT_HANDLER_H
#define EVENT_HANDLER_H

#include <functional>
#include <vector>
#include <utility>

template<typename... FnArgs>
class EventHandler
{
public:
    using FnType = std::function<void(FnArgs...)>;
    
    EventHandler() = default;
    virtual ~EventHandler() = default;
    
    void operator() (FnArgs... args);
    EventHandler<FnArgs...>& operator+=(FnType const& fn);
    EventHandler<FnArgs...>& operator=(FnType const& fn);
    void clear();
    
private:
    std::vector<FnType> fnList_;
};

template<typename... FnArgs>
void EventHandler<FnArgs...>::operator() (FnArgs... args)
{
    // Pass the arguments as lvalues: forwarding them would let the first
    // handler move from a by-value argument (e.g. a std::string) and leave
    // the handlers after it with an empty one.
    for (auto& fn : fnList_)
    {
        fn(args...);
    }
}

template<typename... FnArgs>
EventHandler<FnArgs...>& EventHandler<FnArgs...>::operator+=(FnType const& fn)
{
    fnList_.push_back(fn);
    return *this;
}

template<typename... FnArgs>
EventHandler<FnArgs...>& EventHandler<FnArgs...>::operator=(FnType const& fn)
{
    fnList_.clear();
    fnList_.push_back(fn);
    return *this;
}

template<typename... FnArgs>
void EventHandler<FnArgs...>::clear()
{
    fnList_.clear();
}

#endif // EVENT_HANDLER_H
