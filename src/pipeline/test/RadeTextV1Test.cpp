//==========================================================================
// Name:            RadeTextV1Test.cpp
//
// Purpose:         Tests RADE V1 callsign encoding and decoding (in the EOO).
// Created:         May 20, 2026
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

#include <cassert>
#include <climits>
#include <random>
#include <string>
#include "../RADEReceiveStep.h"
#include "../RADETransmitStep.h"
#include "../rade_text_v1.h"
#include "../../util/logging/ulog.h"

bool testPassed = false;
#include "pipeline_globals.h"

// mt19937 with a fixed seed and its own uniform mapping, rather than
// std::default_random_engine and std::uniform_real_distribution, which each
// standard library implements differently: the same noise on every platform.
std::mt19937 generator(1);
static double uniformNoise()
{
    // About 3 dB less noise than RadeTextTest: V1 gets one EOO per over to
    // decode, and at that level misses one in five.
    return -0.55 + 1.1 * ((double)generator() / 4294967296.0);
}

void OnRadeTextRx(rade_text_v1_t rt, const char* txt_ptr, int length, void* state) 
{
    log_info("Callsign received: %s, length = %d", txt_ptr, length);
    testPassed = length == 4 && strncmp(txt_ptr, "K6AQ", 4) == 0;
}

void addNoise(short* ptr, int size)
{
    for (int i = 0; i < size; i++)
    {
        double noise = 16384 * uniformNoise();
        noise = (noise + (double)ptr[i]) / 0.707;
        if (noise > SHRT_MAX) noise = SHRT_MAX;
        else if (noise < SHRT_MIN) noise = SHRT_MIN;
        ptr[i] = noise;
    }
}

int main()
{
    struct rade* rade;

    // Initialize the speech encoder and decoder
    rade_speech_enc* speechEnc = rade_speech_enc_open();
    assert(speechEnc != nullptr);
    rade_speech_dec* speechDec = rade_speech_dec_open();
    assert(speechDec != nullptr);

    // Initialize RADE
    char modelFile[1];
    modelFile[0] = 0;
    rade_initialize();
    rade = rade_open(modelFile, RADE_USE_C_ENCODER | RADE_USE_C_DECODER);
    assert(rade != nullptr);

    // Initialize RADE text
    rade_text_v1_t txt = rade_text_v1_create();
    assert(txt != nullptr);
    rade_text_v1_enable_stats_output(txt, 1);
    int numEooFloats = rade_n_eoo_bits(rade);
    auto txSyms = std::make_unique<float[]>(numEooFloats);
    rade_text_v1_generate_tx_string(txt, "K6AQ", 4, txSyms.get(), numEooFloats);
    rade_text_v1_set_rx_callback(txt, OnRadeTextRx, nullptr);
    rade_tx_set_eoo_bits(rade, txSyms.get());

    // Initialize RADE steps
    RADEReceiveStep* recvStep = new RADEReceiveStep(
        rade, speechDec, nullptr, +[](RADEReceiveStep*) FREEDV_NONBLOCKING { },
        +[]() FREEDV_NONBLOCKING { return 0.0f; /* no freq shift */ }, txt);
    assert(recvStep != nullptr);
    RADETransmitStep* txStep = new RADETransmitStep(rade, speechEnc);
    assert(txStep != nullptr);

    // "Transmit" ~1 second of audio (including EOO, which carries the
    // callsign) and immediately receive it.
    int nout = 0;
    int noutRx = 0;
    constexpr int SAMPLES_PER_TX = 1638; // 100ms @ 16 kHz sample rate
    short* inputSamples = new short[SAMPLES_PER_TX];
    assert(inputSamples != nullptr);
    memset(inputSamples, 0, sizeof(short) * SAMPLES_PER_TX);
    auto inputSamplesPtr = std::unique_ptr<short[]>(inputSamples);
    for (int count = 0; count < 11; count++)
    {
        auto outputSamples = txStep->execute(inputSamplesPtr.get(), SAMPLES_PER_TX, &nout);
        addNoise(outputSamples, nout);
        recvStep->execute(outputSamples, nout, &noutRx);
    }

    txStep->restartVocoder();
    while (nout > 0)
    {
        auto outputSamples = txStep->execute(inputSamplesPtr.get(), 0, &nout);
        addNoise(outputSamples, nout);
        recvStep->execute(outputSamples, nout, &noutRx);
    }

    // Send silence through to RX step to trigger EOO processing
    recvStep->execute(inputSamplesPtr.get(), SAMPLES_PER_TX, &noutRx);

    delete recvStep;
    delete txStep;

    rade_close(rade); 
    rade_finalize();

    rade_text_v1_destroy(txt);
    rade_speech_dec_close(speechDec);
    rade_speech_enc_close(speechEnc);

    return testPassed ? 0 : 1;
}
