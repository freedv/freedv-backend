//=========================================================================
// Name:            RADEReceiveStep.h
// Purpose:         Describes a demodulation step in the audio pipeline.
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

#ifndef AUDIO_PIPELINE__RADE_RECEIVE_STEP_H
#define AUDIO_PIPELINE__RADE_RECEIVE_STEP_H

#include <atomic>
#include <cstdio>
#include <thread>
#include <functional>
#include <cmath>

#include "IPipelineStep.h"
#include "rade_api.h"
#include "rade_speech.h"
#include "rade_text.h"
#include "rade_text_v1.h"
#include "../util/GenericFIFO.h"
#include "../util/Semaphore.h"
#include "../util/realtime_fp.h"

// textPtr gets the text streamed by a RADE V2 signal, textV1Ptr the text in a
// RADE V1 signal's end-of-over frame. Only the one that matches how dv was
// opened is used; either can be nullptr.
class RADEReceiveStep : public IPipelineStep
{
public:
    RADEReceiveStep(
        struct rade* dv, 
        rade_speech_dec* speechDec,
        rade_text_t textPtr, 
        realtime_fp<void(RADEReceiveStep*)> const& syncFn,
        realtime_fp<float()> const& freqOffsetFn,
        rade_text_v1_t textV1Ptr = nullptr);
    virtual ~RADEReceiveStep();
    
    virtual int getInputSampleRate() const FREEDV_NONBLOCKING override;
    virtual int getOutputSampleRate() const FREEDV_NONBLOCKING override;
    virtual short* execute(short* inputSamples, int numInputSamples, int* numOutputSamples) FREEDV_NONBLOCKING override;
    // Also discards the text decoder's RX state (rade_text_rx_reset()), which
    // takes no lock: like execute(), call it only from the thread that runs
    // the pipeline (see IPipelineStep), never alongside execute().
    virtual void reset() FREEDV_NONBLOCKING override;
    
    int getSync() const { return syncState_.load(std::memory_order_acquire); }
    int getSnr() const { return snr_.load(std::memory_order_acquire); }
    int getMistuneState() const { return currentMistuneState_.load(std::memory_order_acquire); }
    realtime_fp<std::atomic<int>*()> getRxStateFn() { return rxStateFn_; }
    void setRxStateFn(realtime_fp<std::atomic<int>*()> const& rxFn) { rxStateFn_ = rxFn; }
    void* getStateObj() const { return stateObj_; }
    void setStateObj(void* state) { stateObj_ = state; }

private:
    std::atomic<int> syncState_;
    std::atomic<int> snr_;
    struct rade* dv_;
    rade_speech_dec* speechDec_;
    GenericFIFO<short> inputSampleFifo_;
    float* pendingFeatures_;
    int pendingFeaturesIdx_;
    FILE* featuresFile_;
    rade_text_t textPtr_;
    rade_text_v1_t textV1Ptr_;
    realtime_fp<void(RADEReceiveStep*)> syncFn_;
    RADE_COMP* inputBufCplx_;
    short* inputBuf_;
    float* featuresOut_;
    int eooBits_;
    float* eooBitsOut_;
    std::unique_ptr<short[]> outputSamples_;
    
    GenericFIFO<float>* utFeatures_;
    std::thread utFeatureThread_;
    std::atomic<bool> exitingFeatureThread_;
    Semaphore featuresAvailableSem_;
   
    realtime_fp<std::atomic<int>*()> rxStateFn_;
    void* stateObj_;
    
    realtime_fp<float()> freqOffsetFn_;
    RADE_COMP rxFreqOffsetPhaseRectObjs_;
    RADE_COMP* rxFdmOffset_;

    std::atomic<int> currentMistuneState_;

    void utFeatureThreadEntry_();
};

#endif // AUDIO_PIPELINE__RADE_RECEIVE_STEP_H
