//==========================================================================
// Name:            rade_text.cpp
//
// Purpose:         Handles reliable text (e.g. text with FEC).
// Created:         August 15, 2021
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

#include "rade_text_v1.h"

#include <array>
#include <assert.h>
#include <atomic>
#include <cmath>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rade_api.h"
#include "ldpc_code.h"
#include "HRA_56_56.h"
#include "../util/logging/ulog.h"
#include "../util/audio_spin_mutex.h"

using RadeTextV1LDPC = LDPCCode<56, 56>;

#define LDPC_TOTAL_SIZE_BITS (112)
static_assert(RadeTextV1LDPC::CODEWORD_BITS == LDPC_TOTAL_SIZE_BITS, "V1 text is LDPC(112,56)");

#define RADE_TEXT_MAX_LENGTH (8)
#define RADE_TEXT_CRC_LENGTH (1)
#define RADE_TEXT_MAX_RAW_LENGTH (RADE_TEXT_MAX_LENGTH + RADE_TEXT_CRC_LENGTH)

/* Two bytes of text/CRC equal four bytes of LDPC(112,56). */
#define RADE_TEXT_BYTES_PER_ENCODED_SEGMENT (8)

// Noise variance assumed when the one measured from the filler symbols doesn't
// decode. It works as well as the measured value from a clean signal down to
// the weakest that decodes at all.
static constexpr float RETRY_NOISE_VAR = 0.25f;

// What the last locally-generated on-air text encoded to, kept for the BER
// stats below. Process-wide and reached from both sides: rade_text_v1_generate_tx_string()
// runs on the application thread whenever the transmitted callsign changes,
// rade_text_v1_ldpc_decode() reads it on the RX worker thread on every received
// EOO. A spin lock because the reader is a real-time thread and both critical
// sections are single memcpys.
static audio_spin_mutex lastEncodedLock;
static float LastEncodedLDPC[LDPC_TOTAL_SIZE_BITS];
static char LastLDPCAsBits[LDPC_TOTAL_SIZE_BITS];

// The registered callback and its user data swap as one unit: rade_text_v1_set_rx_callback()
// runs on the application thread while the RX worker thread calls the callback.
// A spin lock rather than one atomic pair -- a 16-byte std::atomic needs
// libatomic, which this project does not link.
static audio_spin_mutex rxCallbackLock;

/* Internal definition of rade_text_v1_t. */
typedef struct RadeTextV1Impl
{
    on_text_v1_rx_t text_rx_callback;  // both guarded by rxCallbackLock
    void *callback_state;

    char tx_text[LDPC_TOTAL_SIZE_BITS];
    int tx_text_index;
    int tx_text_length;

    RADE_COMP inbound_pending_syms[LDPC_TOTAL_SIZE_BITS / 2];
    float inbound_pending_amps[LDPC_TOTAL_SIZE_BITS / 2];

    std::atomic<int> enableStats;  // lock-free: see the static_assert below

    int unusedEooBitCount;
    int unusedEooErrCount;

    // Allocated with the object, so that decoding on the RX thread doesn't.
    RadeTextV1LDPC ldpc;

    RadeTextV1Impl()
        : text_rx_callback(nullptr)
        , callback_state(nullptr)
        , tx_text_index(0)
        , tx_text_length(0)
        , enableStats(1)
        , unusedEooBitCount(0)
        , unusedEooErrCount(0)
        , ldpc(HRA_56_56)
    {
        memset(tx_text, 0, LDPC_TOTAL_SIZE_BITS);
        memset(inbound_pending_syms, 0, sizeof(RADE_COMP) * LDPC_TOTAL_SIZE_BITS / 2);
        memset(inbound_pending_amps, 0, sizeof(float) * LDPC_TOTAL_SIZE_BITS / 2);
    }

    RadeTextV1Impl(const RadeTextV1Impl&) = delete;
    RadeTextV1Impl(RadeTextV1Impl&&) noexcept = delete;

} rade_text_v1_impl_t;

// The RX worker reads enableStats on every received EOO, so it has to be plain
// loads and stores: never a libatomic call that could take a lock.
static_assert(std::atomic<int>::is_always_lock_free, "rade_text's enableStats must be lock-free");

// 6 bit character set for text field use:
// 0: ASCII null
// 1-9: ASCII 38-46
// 10-19: ASCII '0'-'9'
// 20-45: ASCII 'A'-'Z'
// 46: ASCII '/'
// 47: ASCII ' '
static void convert_callsign_to_ota_string_(const char *input, char *output, int maxLength)
{
    assert(input != NULL);
    assert(output != NULL);
    assert(maxLength >= 0);

    int outidx = 0;
    for (size_t index = 0; index < (size_t)maxLength; index++)
    {
        if (input[index] == 0)
            break;

        if (input[index] >= 38 && input[index] <= 46)
        {
            output[outidx++] = input[index] - 37;
        }
        else if (input[index] == '/')
        {
            output[outidx++] = 46;
        }
        else if (input[index] >= '0' && input[index] <= '9')
        {
            output[outidx++] = input[index] - '0' + 10;
        }
        else if (input[index] >= 'A' && input[index] <= 'Z')
        {
            output[outidx++] = input[index] - 'A' + 20;
        }
        else if (input[index] >= 'a' && input[index] <= 'z')
        {
            output[outidx++] = toupper(input[index]) - 'A' + 20;
        }
    }
    output[outidx] = 0;
}

static void convert_ota_string_to_callsign_(const char *input, char *output, int maxLength)
{
    assert(input != NULL);
    assert(output != NULL);
    assert(maxLength >= 0);

    int outidx = 0;
    for (size_t index = 0; index < (size_t)maxLength; index++)
    {
        if (input[index] == 0)
            break;
        // Input bytes come only from ldpc_decode's bit packing (six 0/1 bits
        // per byte), so they are always in {1..63} once the 0 break above is
        // passed: each lower bound is implied by the preceding else.
        if (input[index] <= 9)
        {
            output[outidx++] = input[index] + 37;
        }
        else if (input[index] <= 19)
        {
            output[outidx++] = input[index] - 10 + '0';
        }
        else if (input[index] <= 45)
        {
            output[outidx++] = input[index] - 20 + 'A';
        }
        else if (input[index] == 46)
        {
            output[outidx++] = '/';
        }
    }
    output[outidx] = 0;
}

static char calculateCRC8_(char *input, int length)
{
    assert(input != NULL);
    assert(length >= 0);

    unsigned char generator = 0x1D;
    unsigned char crc = 0x00; /* start with 0 so first byte can be 'xored' in */

    while (length > 0)
    {
        unsigned char ch = *input++;
        length--;

        // Break out if we see a null.
        if (ch == 0)
            break;

        crc ^= ch; /* XOR-in the next input byte */

        for (int i = 0; i < 8; i++)
        {
            if ((crc & 0x80) != 0)
            {
                crc = (unsigned char)((crc << 1) ^ generator);
            }
            else
            {
                crc <<= 1;
            }
        }
    }

    return crc;
}

static constexpr int INTERLEAVER_B = 37;
static void deinterleave_comp(RADE_COMP* out, RADE_COMP* in, int syms)
{
    for (int index = 0; index < syms; index++)
    {
        int newIndex = (INTERLEAVER_B * index) % syms;
        out[index].real = in[newIndex].real;
        out[index].imag = in[newIndex].imag;
    }
}

static void interleave_bits(char* out, char* in, int syms)
{
    for (int index = 0; index < syms; index++)
    {
        int newIndex = (INTERLEAVER_B * index) % syms;
        out[2 * newIndex] = in[2 * index];
        out[2 * newIndex + 1] = in[2 * index + 1];
    }
}

static int rade_text_v1_ldpc_decode(rade_text_v1_impl_t *obj, char *dest, float meanAmplitude, float noiseVar)
{
    assert(obj != NULL);
    assert(dest != NULL);

    // Snapshot of the process-wide encode state, so the stats below read one
    // consistent generation rather than a half-overwritten one.
    float lastEncodedLDPC[LDPC_TOTAL_SIZE_BITS];
    char lastLDPCAsBits[LDPC_TOTAL_SIZE_BITS];

    // One load, not two: enableStats is atomic and rade_text_v1_enable_stats_output()
    // runs on the application thread, so the two blocks below could disagree and
    // leave lastEncodedLDPC/lastLDPCAsBits unset while still being read.
    const int stats = obj->enableStats;

    // Calculate raw BER.
    int bitsRaw = 0;
    int errorsRaw = 0;
    if (stats)
    {
        lastEncodedLock.lock();
        memcpy(lastEncodedLDPC, LastEncodedLDPC, sizeof(lastEncodedLDPC));
        memcpy(lastLDPCAsBits, LastLDPCAsBits, sizeof(lastLDPCAsBits));
        lastEncodedLock.unlock();

        for (int index = 0; index < LDPC_TOTAL_SIZE_BITS; index++)
        {
            bitsRaw++;
            float* pendingFloats = (float*)obj->inbound_pending_syms;
            //log_info("LastEncodedLDPC[%d] = %f, pendingFloats[%d] = %f", index, LastEncodedLDPC[index], index, pendingFloats[index]);
            int err = (lastEncodedLDPC[index] * pendingFloats[index]) < 0;
            if (err)
            {
                errorsRaw++;
            }
        }
    }

    log_info("mean amplitude: %f", meanAmplitude);
    log_info("noise var: %f", noiseVar);

    float sigma2 = noiseVar; 
    if (sigma2 < 1e-6f) sigma2 = 1e-6f;

    // Two bits per QPSK symbol: (1,0) = 00, (0,1) = 01, (0,-1) = 10, (-1,0) = 11.
    // That's Gray coded, so each bit is independently a BPSK symbol along a
    // diagonal, I+Q for the first bit and I-Q for the second, with an exact LLR
    // of (I+Q)/sigma^2 and (I-Q)/sigma^2. LDPCCode's BPSK LLR is 2*r/sigma^2,
    // hence the halves.
    float bitSyms[LDPC_TOTAL_SIZE_BITS];
    float bitAmps[LDPC_TOTAL_SIZE_BITS];
    for (int index = 0; index < LDPC_TOTAL_SIZE_BITS / 2; index++)
    {
        const RADE_COMP& sym = obj->inbound_pending_syms[index];
        bitSyms[2 * index] = 0.5f * (sym.real + sym.imag);
        bitSyms[2 * index + 1] = 0.5f * (sym.real - sym.imag);
        bitAmps[2 * index] = bitAmps[2 * index + 1] = obj->inbound_pending_amps[index];
    }

    auto decodeResult = obj->ldpc.decode(bitSyms, bitAmps, sigma2);

    if (stats)
    {
        // Calculate coded BER.
        int bitsCoded = 0;
        int errorsCoded = 0;
        for (int index = 0; index < LDPC_TOTAL_SIZE_BITS / 2; index++)
        {
            bitsCoded++;
            int err = lastLDPCAsBits[index] != decodeResult.message[index];
            if (err)
            {
                errorsCoded++;
            } 
        }

        log_info("EOO Tbits:   %6d Terr: %6d BER: %4.3f", bitsRaw + obj->unusedEooBitCount, errorsRaw + obj->unusedEooErrCount, 
            (float)(errorsRaw + obj->unusedEooErrCount) / (bitsRaw + obj->unusedEooBitCount + 1E-12));
        log_info("Raw Tbits:   %6d Terr: %6d BER: %4.3f", bitsRaw, errorsRaw, (float)errorsRaw / (bitsRaw + 1E-12));
        float coded_ber = (float)errorsCoded / (bitsCoded + 1E-12);
        log_info("Coded Tbits: %6d Terr: %6d BER: %4.3f", bitsCoded, errorsCoded, coded_ber);
    }

    log_info("decode converged: %d", decodeResult.converged);
    if (decodeResult.converged)
    {
        memset(dest, 0, RADE_TEXT_BYTES_PER_ENCODED_SEGMENT);

        for (int bitIndex = 0; bitIndex < 8; bitIndex++)
        {
            if (decodeResult.message[bitIndex])
                dest[0] |= 1 << bitIndex;
        }
        for (int bitIndex = 8; bitIndex < (LDPC_TOTAL_SIZE_BITS / 2); bitIndex++)
        {
            int bitsSinceCrc = bitIndex - 8;
            if (decodeResult.message[bitIndex])
                dest[1 + (bitsSinceCrc / 6)] |= (1 << (bitsSinceCrc % 6));
        }
    }

    return decodeResult.converged;
}

/* Decode received symbols from RADE decoder. */
void rade_text_v1_rx(rade_text_v1_t ptr, float *syms, int symSize)
{
    rade_text_v1_impl_t *obj = ptr;
    assert(obj != NULL);

    // Deinterleave received bits.
    deinterleave_comp(obj->inbound_pending_syms, (RADE_COMP*)syms, LDPC_TOTAL_SIZE_BITS / 2);

    // Calculate RMS of all symbols
    float rms = 0;
    float ss = 0;
    int ssCnt = 0;
    obj->unusedEooBitCount = 0;
    obj->unusedEooErrCount = 0;
    for (int index = 0; index < symSize; index++)
    {
        if (index < (LDPC_TOTAL_SIZE_BITS / 2))
        {
            RADE_COMP *sym = &obj->inbound_pending_syms[index];
            rms += sym->real * sym->real + sym->imag * sym->imag;
        }
        else
        {
            // This is the unused part of the EOO that was filled with a known sequence.
            float* sym = &syms[2 * index];
            float sym_amp = std::sqrt(sym[0] * sym[0] + sym[1] * sym[1]);
            if (sym_amp > 0)
            {
                ss += std::pow(1 - sym[0] / sym_amp, 2);
                ss += std::pow(0 - sym[1] / sym_amp, 2);
                ssCnt += 2;
            }
            if (obj->enableStats)
            {
                obj->unusedEooBitCount += 2;

                // Note: the expected sym[0] should always be 0, so
                // the EOO formula (expected * real < 0) won't take it
                // into consideration.
                int err = sym[1] < 0;
                if (err) obj->unusedEooErrCount++;
            }
        }
    }
    rms = sqrtf(rms / symSize);

    // Copy over symbols prior to decode.
    for (int index = 0; index < LDPC_TOTAL_SIZE_BITS / 2; index++)
    {
        RADE_COMP *sym = &obj->inbound_pending_syms[index];
        float sym_amp = sqrtf(sym->real * sym->real + sym->imag * sym->imag);
        sym->real /= sym_amp;
        sym->imag /= sym_amp;
        obj->inbound_pending_amps[index] = sym_amp;
        log_debug("RX symbol: %f, %f, amp: %f", sym->real, sym->imag, sym_amp);
    }

    // We have all the bits we need, so we're ready to decode.
    char decodedStr[RADE_TEXT_MAX_RAW_LENGTH + 1];
    char rawStr[RADE_TEXT_MAX_RAW_LENGTH + 1];
    memset(rawStr, 0, RADE_TEXT_MAX_RAW_LENGTH + 1);
    memset(decodedStr, 0, RADE_TEXT_MAX_RAW_LENGTH + 1);

    float noiseVar = ss / (ssCnt - 1);
    int converged = rade_text_v1_ldpc_decode(obj, rawStr, rms, noiseVar);
    if (!converged && !(noiseVar <= RETRY_NOISE_VAR))
    {
        // Not every V1 implementation sends the filler we expect, which makes
        // a good signal look like pure noise. Try again without relying on it.
        converged = rade_text_v1_ldpc_decode(obj, rawStr, rms, RETRY_NOISE_VAR);
    }
    if (converged)
    {
        // BER is under limits.
        convert_ota_string_to_callsign_(&rawStr[RADE_TEXT_CRC_LENGTH], &decodedStr[RADE_TEXT_CRC_LENGTH],
                                        RADE_TEXT_MAX_LENGTH);
        decodedStr[0] = rawStr[0]; // CRC

        // Get expected and actual CRC.
        unsigned char receivedCRC = decodedStr[0];
        unsigned char calcCRC = calculateCRC8_(&rawStr[RADE_TEXT_CRC_LENGTH], RADE_TEXT_MAX_LENGTH);

        log_info("rxCRC: %d, calcCRC: %d, decodedStr: %s", receivedCRC, calcCRC, &decodedStr[RADE_TEXT_CRC_LENGTH]);

        on_text_v1_rx_t cbFn;
        void *cbState;
        rxCallbackLock.lock();
        cbFn = obj->text_rx_callback;
        cbState = obj->callback_state;
        rxCallbackLock.unlock();
        if (receivedCRC == calcCRC && cbFn)
        {
            // Called outside the lock: the callback is application code and may
            // come back into the rade_text API.
            cbFn(obj, &decodedStr[RADE_TEXT_CRC_LENGTH], strlen(&decodedStr[RADE_TEXT_CRC_LENGTH]), cbState);
        }
    }
}

rade_text_v1_t rade_text_v1_create()
{
    rade_text_v1_impl_t *ret = new RadeTextV1Impl();
    assert(ret != NULL);

    return ret;
}

void rade_text_v1_destroy(rade_text_v1_t ptr)
{
    assert(ptr != NULL);
    auto impl = ptr;
    delete impl;
}

void rade_text_v1_generate_tx_string(rade_text_v1_t ptr, const char *str, int strlength, float *syms, int symSize)
{
    rade_text_v1_impl_t *impl = ptr;
    assert(impl != NULL);

    char tmp[RADE_TEXT_MAX_RAW_LENGTH + 1];
    memset(tmp, 0, RADE_TEXT_MAX_RAW_LENGTH + 1);

    // strlength is caller-supplied: clamp it into [0, RADE_TEXT_MAX_LENGTH]. A
    // negative value otherwise becomes a huge (size_t) loop bound in
    // convert_callsign_to_ota_string_, which then copies input until it finds a
    // NUL and writes past the end of `tmp` (ASan stack-buffer-overflow).
    int textLength = strlength < 0
        ? 0
        : (strlength < RADE_TEXT_MAX_LENGTH ? strlength : RADE_TEXT_MAX_LENGTH);
    convert_callsign_to_ota_string_(str, &tmp[RADE_TEXT_CRC_LENGTH], textLength);

    int txt_length = strlen(&tmp[RADE_TEXT_CRC_LENGTH]);
    if (txt_length >= RADE_TEXT_MAX_LENGTH)
    {
        txt_length = RADE_TEXT_MAX_LENGTH;
    }
    impl->tx_text_length = LDPC_TOTAL_SIZE_BITS;
    impl->tx_text_index = 0;
    unsigned char crc = calculateCRC8_(&tmp[RADE_TEXT_CRC_LENGTH], txt_length);
    tmp[0] = crc;

    // Encode block of text using LDPC(112,56).
    std::array<uint8_t, LDPC_TOTAL_SIZE_BITS / 2> ibits{};  // zero-initialize; bits not explicitly set below must be 0
    unsigned char pbits[LDPC_TOTAL_SIZE_BITS / 2];
    memset(pbits, 0, LDPC_TOTAL_SIZE_BITS / 2);
    for (int index = 0; index < 8; index++)
    {
        ibits[index] = 0;
        if (tmp[0] & (1 << index))
            ibits[index] = 1;
    }

    // Pack 6 bit characters into single LDPC block.
    for (int ibitsBitIndex = 8; ibitsBitIndex < (LDPC_TOTAL_SIZE_BITS / 2); ibitsBitIndex++)
    {
        int bitsFromCrc = ibitsBitIndex - 8;
        unsigned int byte = tmp[RADE_TEXT_CRC_LENGTH + bitsFromCrc / 6];
        unsigned int bitToCheck = bitsFromCrc % 6;
        // fprintf(stderr, "bit index: %d, byte: %x, bit to check: %d, result:
        // %d\n", ibitsBitIndex, byte, bitToCheck, (byte & (1 << bitToCheck)) != 0);

        if (byte & (1 << bitToCheck))
        {
            ibits[ibitsBitIndex] = 1;
        }
    }

    auto totalBits = impl->ldpc.encode(ibits);
    memcpy(pbits, &totalBits[LDPC_TOTAL_SIZE_BITS / 2], LDPC_TOTAL_SIZE_BITS / 2);

    // Split LDPC encoded bits into individual bits, with the first
    // RADE_TEXT_UW_LENGTH_BITS being UW.
    char tmpbits[LDPC_TOTAL_SIZE_BITS];

    memset(impl->tx_text, 0, LDPC_TOTAL_SIZE_BITS);
    memcpy(&tmpbits[0], &ibits[0], LDPC_TOTAL_SIZE_BITS / 2);
    memcpy(&tmpbits[LDPC_TOTAL_SIZE_BITS / 2], &pbits[0], LDPC_TOTAL_SIZE_BITS / 2);
    lastEncodedLock.lock();
    memcpy(LastLDPCAsBits, tmpbits, LDPC_TOTAL_SIZE_BITS);
    lastEncodedLock.unlock();

    // Interleave the bits together to enhance fading performance.
    interleave_bits(&impl->tx_text[0], tmpbits, LDPC_TOTAL_SIZE_BITS / 2);

    // Generate floats based on the bits.
    char debugString[256];
    for (int index = 0; index < LDPC_TOTAL_SIZE_BITS / 2; index++)
    {
        char *ptr = &impl->tx_text[2 * index];
        if (*ptr == 0 && *(ptr + 1) == 0)
        {
            syms[2 * index] = 1;
            syms[2 * index + 1] = 0;
        }
        else if (*ptr == 0)
        {
            // tx_text bytes are packed bits ({0,1} only: memset + interleave
            // of 0/1 message+parity bits), so *(ptr+1) == 1 is forced here.
            syms[2 * index] = 0;
            syms[2 * index + 1] = 1;
        }
        else if (*(ptr + 1) == 0)
        {
            // *ptr == 1 is forced by the two arms above plus the bit domain.
            syms[2 * index] = 0;
            syms[2 * index + 1] = -1;
        }
        else
        {
            // Remaining pair is (1, 1).
            syms[2 * index] = -1;
            syms[2 * index + 1] = 0;
        }
        // tx_text bytes are 0 or 1 (see above).
        debugString[2 * index] = '0' + *ptr;
        debugString[2 * index + 1] = '0' + *(ptr + 1);
    }

    if (impl->enableStats)
    {
        // Copy floats into memory so we can compare them later (for BER calc).
        lastEncodedLock.lock();
        memcpy(LastEncodedLDPC, syms, LDPC_TOTAL_SIZE_BITS * sizeof(float));
        lastEncodedLock.unlock();
    }

    debugString[LDPC_TOTAL_SIZE_BITS] = 0;
    log_debug("generated bits: %s", debugString);

    if (symSize > LDPC_TOTAL_SIZE_BITS)
    {
        for (int index = LDPC_TOTAL_SIZE_BITS; index < symSize; index++)
        {
            syms[index] = index % 2 ? 0 : 1;
        }
    }
}

void rade_text_v1_set_rx_callback(rade_text_v1_t ptr, on_text_v1_rx_t text_rx_fn, void *state)
{
    rade_text_v1_impl_t *impl = ptr;
    assert(impl != NULL);

    rxCallbackLock.lock();
    impl->text_rx_callback = text_rx_fn;
    impl->callback_state = state;
    rxCallbackLock.unlock();
}

void rade_text_v1_enable_stats_output(rade_text_v1_t ptr, int enable)
{
    rade_text_v1_impl_t *impl = ptr;
    assert(impl != NULL);

    impl->enableStats = enable;
}
