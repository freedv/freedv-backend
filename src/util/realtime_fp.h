//=========================================================================
// Name:            realtime_fp.h
// Purpose:         RT-safe equivalent to std::function.
//                  Note: adapted from Clang function effects analysis docs.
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

#ifndef REALTIME_FP_H
#define REALTIME_FP_H

#include <utility>
#include "freedv_sanitizers.h"

template <typename>
class realtime_fp;

template <typename R, typename... Args>
class realtime_fp<R(Args...)> {
public:
  using impl_t = R (*)(Args...) FREEDV_NONBLOCKING_EXCEPT;

  realtime_fp() = default;
  realtime_fp(impl_t f) : mImpl{ f } {}

  virtual ~realtime_fp() = default;

  virtual R operator()(Args... args) const FREEDV_NONBLOCKING
  {
    return mImpl(std::forward<Args>(args)...);
  }

protected:
  impl_t mImpl{ nullptr };
};

// deduction guide (like std::function's)
template< class R, class... ArgTypes >
realtime_fp( R(*)(ArgTypes...) ) -> realtime_fp<R(ArgTypes...)>;

#endif // REALTIME_FP_H
