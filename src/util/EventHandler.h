//=========================================================================
// Name:            EventHandler.h
// Purpose:         List of functions that handle an event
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
