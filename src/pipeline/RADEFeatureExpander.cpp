//=========================================================================
// Name:            RADEFeatureExpander.cpp
// Purpose:         Fills in the high band of RADE's input features when
//                  the mic only gives 8 kHz audio.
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

#include <cmath>
#include <cstring>

#include "RADEFeatureExpander.h"

// Feature layout (see Opus's lpcnet.h): NB_BANDS cepstral band energies, then
// the pitch period and the pitch correlation.
#define BWE_NB_BANDS 18
#define BWE_PITCH_CORR (BWE_NB_BANDS + 1)

static_assert(BWE_CONV_IN_SIZE == BWE_NB_BANDS + 2, "model input should be the bands, pitch and correlation");
static_assert(BWE_OUT_OUT_SIZE == BWE_NB_BANDS + 1, "model output should be the bands and correlation");
static_assert(BWE_NB_GRUS == 2, "process() runs two GRUs");
static_assert(BWE_CONV_OUT_SIZE == BWE_GRU_SIZE, "the first GRU takes the convolution's output");

namespace {

// out = bias + weights * in, with weights column-major ([nIn][nOut], as
// export_c.py writes them), so the inner loop runs over contiguous memory
// and vectorizes.
void Dense_(const float* weights, const float* bias, int nIn, int nOut, const float* in, float* out) FREEDV_NONBLOCKING
{
    for (int o = 0; o < nOut; o++)
    {
        out[o] = bias[o];
    }
    for (int i = 0; i < nIn; i++)
    {
        const float x = in[i];
        const float* column = weights + i * nOut;
        for (int o = 0; o < nOut; o++)
        {
            out[o] += column[o] * x;
        }
    }
}

float Sigmoid_(float x) FREEDV_NONBLOCKING
{
    FREEDV_BEGIN_VERIFIED_SAFE
    return 1.0f / (1.0f + std::exp(-x));
    FREEDV_END_VERIFIED_SAFE
}

float Tanh_(float x) FREEDV_NONBLOCKING
{
    FREEDV_BEGIN_VERIFIED_SAFE
    return std::tanh(x);
    FREEDV_END_VERIFIED_SAFE
}

// One step of a single-layer GRU, as torch.nn.GRU computes it (gates r, z
// and n, separate input and recurrent biases). Updates state in place.
void Gru_(const float* inputWeights, const float* inputBias,
          const float* recurrentWeights, const float* recurrentBias,
          int nIn, const float* in, float* state) FREEDV_NONBLOCKING
{
    constexpr int N = BWE_GRU_SIZE;
    float fromInput[3 * N];
    float fromState[3 * N];

    Dense_(inputWeights, inputBias, nIn, 3 * N, in, fromInput);
    Dense_(recurrentWeights, recurrentBias, N, 3 * N, state, fromState);

    for (int i = 0; i < N; i++)
    {
        float r = Sigmoid_(fromInput[i] + fromState[i]);
        float z = Sigmoid_(fromInput[N + i] + fromState[N + i]);
        float n = Tanh_(fromInput[2 * N + i] + r * fromState[2 * N + i]);
        state[i] = (1.0f - z) * n + z * state[i];
    }
}

} // namespace

RADEFeatureExpander::RADEFeatureExpander()
{
    reset();
}

void RADEFeatureExpander::reset() FREEDV_NONBLOCKING
{
    memset(convIn_, 0, sizeof(convIn_));
    memset(gru1State_, 0, sizeof(gru1State_));
    memset(gru2State_, 0, sizeof(gru2State_));
    firstFrame_ = true;
}

void RADEFeatureExpander::process(float* features) FREEDV_NONBLOCKING
{
    constexpr int CURRENT = BWE_CONV_STATE_SIZE; // where this frame's input goes
    float conv[BWE_CONV_OUT_SIZE];
    float out[BWE_OUT_OUT_SIZE];

    // The model was trained with the convolution seeing copies of the first
    // frame before the start of the speech, rather than silence.
    if (firstFrame_)
    {
        for (int index = 0; index < CURRENT; index += BWE_CONV_IN_SIZE)
        {
            memcpy(&convIn_[index], features, sizeof(float) * BWE_CONV_IN_SIZE);
        }
        firstFrame_ = false;
    }
    memcpy(&convIn_[CURRENT], features, sizeof(float) * BWE_CONV_IN_SIZE);

    // The input normalization is folded into the convolution's weights.
    Dense_(bwe_conv_weights, bwe_conv_bias, BWE_CONV_KERNEL_SIZE * BWE_CONV_IN_SIZE, BWE_CONV_OUT_SIZE, convIn_, conv);
    for (int index = 0; index < BWE_CONV_OUT_SIZE; index++)
    {
        conv[index] = Tanh_(conv[index]);
    }
    memmove(convIn_, &convIn_[BWE_CONV_IN_SIZE], sizeof(float) * CURRENT);

    Gru_(bwe_gru1_input_weights, bwe_gru1_input_bias, bwe_gru1_recurrent_weights, bwe_gru1_recurrent_bias,
         BWE_CONV_OUT_SIZE, conv, gru1State_);
    Gru_(bwe_gru2_input_weights, bwe_gru2_input_bias, bwe_gru2_recurrent_weights, bwe_gru2_recurrent_bias,
         BWE_GRU_SIZE, gru1State_, gru2State_);
    Dense_(bwe_out_weights, bwe_out_bias, BWE_GRU_SIZE, BWE_OUT_OUT_SIZE, gru2State_, out);

    // The model predicts the difference from the narrowband features.
    for (int index = 0; index < BWE_NB_BANDS; index++)
    {
        features[index] += out[index];
    }
    features[BWE_PITCH_CORR] += out[BWE_NB_BANDS];
}
