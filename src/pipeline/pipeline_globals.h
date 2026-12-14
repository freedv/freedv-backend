//==========================================================================
// Name:            pipeline_globals.h
//
// Purpose:         State the pipeline shares with the program using it.
// Created:         December 14, 2026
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
//==========================================================================

#ifndef PIPELINE_GLOBALS_H
#define PIPELINE_GLOBALS_H

#include <atomic>
#include <string>

// Defined in pipeline_tx_globals.cpp and pipeline_ut_globals.cpp, a pair in
// each and nothing else, so that a program linking the static libraries can
// still define either pair itself (freedv-gui does): the linker then never
// takes that file, rather than finding two definitions. A program using the
// shared libraries must use these, not define its own.

// Transmitting (MinimalTxRxThread reads it; the program sets it).
extern std::atomic<bool> g_tx;

// Transmission ending: MinimalTxRxThread sends what's left, then stops.
extern std::atomic<bool> endingTx;

// Unit tests: when not empty, RADETransmitStep/RADEReceiveStep write the
// features they encode/decode to these files.
extern std::string utTxFeatureFile;
extern std::string utRxFeatureFile;

#endif // PIPELINE_GLOBALS_H
