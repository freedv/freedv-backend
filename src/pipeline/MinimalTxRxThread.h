//=========================================================================
// Name:            MinimalTxRxThread.h
// Purpose:         Implements the main processing thread for audio I/O.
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

#ifndef MINIMAL_TX_RX_THREAD_H
#define MINIMAL_TX_RX_THREAD_H

#include <assert.h>
#include <functional>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>

#include "../pipeline/AudioPipeline.h"
#include "../util/IRealtimeHelper.h"
#include "../util/Semaphore.h"
#include "rade_api.h"
#include "rade_speech.h"
#include "../pipeline/paCallbackData.h"
#include "../pipeline/rade_text.h"
#include "../pipeline/RADETransmitStep.h"

class RADEReceiveStep;

//#define ENABLE_PROCESSING_STATS

//-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=--=-=-=-=
// class MinimalTxRxThread - tx/rx processing thread
//-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=--=-=-=-=
class MinimalTxRxThread
{
public:
    MinimalTxRxThread(bool tx, int inputSampleRate, int outputSampleRate, std::shared_ptr<IRealtimeHelper> helper, struct rade* rade, rade_speech_enc* speechEnc, rade_speech_dec* speechDec, rade_text_t radeText, paCallBackData* cbData) 
        : rade_(rade)
        , speechEnc_(speechEnc)
        , speechDec_(speechDec)
        , cbData_(cbData)
        , m_tx(tx)
        , m_run(1)
        , pipeline_(nullptr)
        , inputSampleRate_(inputSampleRate)
        , outputSampleRate_(outputSampleRate)
        , hasEooBeenSent_(false)
        , helper_(std::move(helper))
        , deferReset_(false)
        , radeText_(radeText)
        , txStep_(nullptr)
        , rxStep_(nullptr)
        , rxGapSeen_(false)
        , rxStepResets_(0)
        , disableTxProcessing_(false)
    { 
        assert(inputSampleRate_ > 0);
        assert(outputSampleRate_ > 0);

        auto numSamples = std::max(inputSampleRate_, outputSampleRate_);
        inputSamples_ = std::make_unique<short[]>(numSamples);
        assert(inputSamples_ != nullptr);
        inputSamplesZeros_ = std::make_unique<short[]>(numSamples);
        assert(inputSamplesZeros_ != nullptr);
        memset(inputSamplesZeros_.get(), 0, numSamples * sizeof(short));

        // Initialize sync
        sync_.store(0, std::memory_order_release);
    }
    
    virtual ~MinimalTxRxThread()
    {
        // Free allocated buffer
        stop();
        inputSamples_ = nullptr;
    }

    // Disables the TX side's audio processing (noise suppression, AGC and
    // level adjustment) around the RADE modulator; RX has none to disable.
    // Intended for use only for tests. Must be called prior to start().
    void disableTxProcessing()
    {
        disableTxProcessing_ = true;
    }

    void start()
    {
        thread_ = std::thread(std::bind(&MinimalTxRxThread::Entry, this));
    }

    void stop()
    {
        m_run.store(false, std::memory_order_release);
        // A worker parked between readySem_ and its processing loop -- one
        // that was started but never told to begin, because setup failed
        // after waitForReady() -- would otherwise never see m_run go false,
        // and the join below would wait forever. Woken, it clears the FIFOs
        // and the loop test ends it.
        startSem_.signal();
        if (thread_.joinable())
        {
            thread_.join();
        }
    }

    // thread execution starts here
    void *Entry();

    void waitForReady() { readySem_.wait(); }
    void signalToStart() { startSem_.signal(); }
    
    int getTxNNomModemSamples() const;
    int getRxNumSpeechSamples() const;

    signed char getSnr() { return snr_.load(std::memory_order_acquire); }
    int getSync() { return sync_.load(std::memory_order_acquire); }

    // How many times the RX worker has reset its receive step: once as each
    // session starts, and again each time receiving resumes after a
    // transmission. Lets the tests see those resets happen, which otherwise
    // only show as the text decoder's combining starting afresh.
    int getRxStepResetCount() const { return rxStepResets_.load(std::memory_order_acquire); }

private:
    struct rade* rade_;
    rade_speech_enc* speechEnc_;
    rade_speech_dec* speechDec_;
    paCallBackData* cbData_;
    bool  m_tx;
    std::atomic<bool>  m_run;
    std::unique_ptr<AudioPipeline> pipeline_;
    int inputSampleRate_;
    int outputSampleRate_;
    bool hasEooBeenSent_;
    std::shared_ptr<IRealtimeHelper> helper_;
    std::unique_ptr<short[]> inputSamples_;
    std::unique_ptr<short[]> inputSamplesZeros_;
    bool deferReset_;
    rade_text_t radeText_;
    std::thread thread_;
    // Set by the worker thread when it builds the TX pipeline and cleared
    // before it deletes it; only the worker dereferences it. Null on an RX
    // thread.
    std::atomic<RADETransmitStep*> txStep_;
    // The worker's RX step, set when it builds the RX pipeline and only ever
    // dereferenced by the worker. Null on a TX thread.
    RADEReceiveStep* rxStep_;
    // Set while transmitting (RX input is dropped) so the resume can reset the
    // RX step.
    bool rxGapSeen_;
    std::atomic<int> rxStepResets_;
    bool disableTxProcessing_;
    std::atomic<signed char> snr_;
    std::atomic<int> sync_;

    Semaphore readySem_;
    Semaphore startSem_;

#if defined(ENABLE_PROCESSING_STATS)
    int numTimeSamples_;
    double minDuration_;
    std::time_t minTime_;
    double maxDuration_;
    std::time_t maxTime_;
    double sumDuration_;
    double sumDoubleDuration_;
    std::chrono::time_point<std::chrono::high_resolution_clock> timeStart_;
    
    void resetStats_();
    void startTimer_();
    void endTimer_();
    void reportStats_();    
#endif // defined(ENABLE_PROCESSING_STATS)
    
    void initializePipeline_();
    void txProcessing_(IRealtimeHelper* helper) noexcept
#if defined(__clang__)
#if defined(__has_feature) && __has_feature(realtime_sanitizer)
[[clang::nonblocking]]
#endif // defined(__has_feature) && __has_feature(realtime_sanitizer)
#endif // defined(__clang__)
    ;

    void rxProcessing_(IRealtimeHelper* helper) noexcept
#if defined(__clang__)
#if defined(__has_feature) && __has_feature(realtime_sanitizer)
[[clang::nonblocking]]
#endif // defined(__has_feature) && __has_feature(realtime_sanitizer)
#endif // defined(__clang__)
    ;

    void clearFifos_();
};

#endif // MINIMAL_TX_RX_THREAD_H
