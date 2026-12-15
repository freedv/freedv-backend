//==========================================================================
// Name:            paCallbackData.h
//
// Purpose:         State shared between the audio callbacks and the TX/RX
//                  pipelines.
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

#ifndef AUDIO_PIPELINE_PA_CALLBACK_DATA_H
#define AUDIO_PIPELINE_PA_CALLBACK_DATA_H

#include "../util/GenericFIFO.h"
#include "../util/audio_spin_mutex.h"

//-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=--=-=-=-=
// paCallBackData
//-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=-=--=-=-=-=
typedef struct paCallBackData
{
    paCallBackData()
        : infifo1(nullptr)
        , outfifo1(nullptr)
        , infifo2(nullptr)
        , outfifo2(nullptr)
        , sbqMicInBass(nullptr)
        , sbqMicInTreble(nullptr)
        , sbqMicInMid(nullptr)
        , sbqMicInVol(nullptr)
        , sbqSpkOutBass(nullptr)
        , sbqSpkOutTreble(nullptr)
        , sbqSpkOutMid(nullptr)
        , sbqSpkOutVol(nullptr)
        , micInEQEnable(false)
        , spkOutEQEnable(false)
        , leftChannelVoxTone(false)
        , voxTonePhase(0.0)
        , isTuning(false)
        , tuneSineWaveSampleNumber(0)
    {
        // empty
    }

    // The pointers below are read on every pass of a MinimalTxRxThread worker
    // and are not atomic: assign them before starting the thread (its start
    // handshake orders that write against the worker's first loop pass).
    // Re-pointing one while a worker runs races those reads, and freeing the old
    // FIFO can pull it out from under a worker that is inside it.
    // FIFOs attached to first sound card
    GenericFIFO<short>    *infifo1;
    GenericFIFO<short>    *outfifo1;

    // FIFOs attached to second sound card
    GenericFIFO<short>    *infifo2;
    GenericFIFO<short>    *outfifo2;

    // EQ filter states
    void* sbqMicInBass;
    void* sbqMicInTreble;
    void* sbqMicInMid;
    void* sbqMicInVol;
    void* sbqSpkOutBass;
    void* sbqSpkOutTreble;
    void* sbqSpkOutMid;
    void* sbqSpkOutVol;
    audio_spin_mutex micEqLock;
    audio_spin_mutex spkEqLock;

    std::atomic<bool> micInEQEnable;
    std::atomic<bool> spkOutEQEnable;

    // optional loud tone on left channel to reliably trigger vox
    std::atomic<bool> leftChannelVoxTone;
    float             voxTonePhase;

    // Temporary buffers for reading and writing
    std::unique_ptr<short[]> tmpReadRxBuffer_;
    std::unique_ptr<short[]> tmpReadTxBuffer_;
    std::unique_ptr<short[]> tmpWriteRxBuffer_;
    std::unique_ptr<short[]> tmpWriteTxBuffer_;

    // Tune state
    std::atomic<bool> isTuning;
    std::atomic<int> tuneSineWaveSampleNumber;
} paCallBackData;

#endif // AUDIO_PIPELINE_PA_CALLBACK_DATA_H
