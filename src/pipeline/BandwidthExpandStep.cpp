//=========================================================================
// Name:            BandwidthExpandStep.cpp
// Purpose:         Implements BBWENet from the Opus project (which expands 
//                  audio from 16kHz to 48kHz).
//
// Authors:         Mooneer Salem
// License:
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
//=========================================================================

#include <algorithm>

#include "BandwidthExpandStep.h"

#include <cassert>

#define INPUT_SAMPLE_RATE RADE_BWE_INPUT_SAMPLE_RATE
#define OUTPUT_SAMPLE_RATE RADE_BWE_OUTPUT_SAMPLE_RATE
#define BWE_FRAME_SIZE RADE_BWE_MAX_FRAME_SAMPLES

BandwidthExpandStep::BandwidthExpandStep()
    : bwe_(nullptr)
    , inputSampleFifo_(INPUT_SAMPLE_RATE / 2)
{
    // Pre-allocate buffers so we don't have to do so during real-time operation.
    outputSamples_ = std::make_unique<short[]>(OUTPUT_SAMPLE_RATE);
    assert(outputSamples_ != nullptr);

    tmpInput_ = std::make_unique<short[]>(BWE_FRAME_SIZE);
    assert(tmpInput_ != nullptr);

    // NULL only if out of memory or librade was built without Opus's OSCE,
    // and the rade_c build here always enables it.
    bwe_ = rade_bwe_open();
    assert(bwe_ != nullptr);
}

BandwidthExpandStep::~BandwidthExpandStep()
{
    rade_bwe_close(bwe_);
}

int BandwidthExpandStep::getInputSampleRate() const FREEDV_NONBLOCKING
{
    return INPUT_SAMPLE_RATE;
}

int BandwidthExpandStep::getOutputSampleRate() const FREEDV_NONBLOCKING
{
    return OUTPUT_SAMPLE_RATE;
}

short* BandwidthExpandStep::execute(short* inputSamples, int numInputSamples, int* numOutputSamples) FREEDV_NONBLOCKING
{
    *numOutputSamples = 0;
    short* outputSamples = outputSamples_.get();
    short* tmpOutput = outputSamples;
    short* tmpInput = tmpInput_.get();
    const int outputPerFrame = BWE_FRAME_SIZE * (OUTPUT_SAMPLE_RATE / INPUT_SAMPLE_RATE);

    // Feed the input FIFO in pieces that fit: it holds half a second, and a
    // larger block written in one go would be rejected outright.
    // outputSamples_ holds one second of expanded audio; stop when it's full so
    // a caller handing over more than a second of 16 kHz input can't write past
    // the end (whatever is left over is dropped, as in ResampleStep).
    while (numInputSamples > 0 && inputSamples != nullptr &&
           *numOutputSamples + outputPerFrame <= OUTPUT_SAMPLE_RATE)
    {
        int samplesToWrite = std::min(inputSampleFifo_.numFree(), numInputSamples);
        inputSampleFifo_.write(inputSamples, samplesToWrite);
        inputSamples += samplesToWrite;
        numInputSamples -= samplesToWrite;

        while (inputSampleFifo_.numUsed() >= BWE_FRAME_SIZE &&
               *numOutputSamples + outputPerFrame <= OUTPUT_SAMPLE_RATE)
        {
            inputSampleFifo_.read(tmpInput, BWE_FRAME_SIZE);

            // Run BBWENet. Expects BWE_FRAME_SIZE * 3 buffer for output.
            rade_bwe_process(bwe_, tmpInput, BWE_FRAME_SIZE, tmpOutput);

            tmpOutput += outputPerFrame;
            *numOutputSamples += outputPerFrame;
        }
    }

    return outputSamples;
}

void BandwidthExpandStep::reset() FREEDV_NONBLOCKING
{
    inputSampleFifo_.reset();
    rade_bwe_reset(bwe_);
}
