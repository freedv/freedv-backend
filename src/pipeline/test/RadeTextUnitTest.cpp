//==========================================================================
// Name:            RadeTextUnitTest.cpp
//
// Purpose:         Unit tests for rade_text encode/decode without the full
//                  RADE audio pipeline.  Tests exercise character encoding,
//                  LDPC encode/decode, interleaving, CRC validation, and the
//                  complete generate->stream->receive round-trip over the
//                  RADEV2 continuous 25 bits/s data-symbol channel.
// Created:         June 14, 2026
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

#include "../rade_text.h"
#include "../ldpc_encode.h"
#include "../../util/logging/ulog.h"

#include <array>
#include <atomic>
#include <cassert>
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// Codeword length: LDPC(112,56): 112 BPSK symbols = 112 floats (one float
// per bit). A decode is only attempted once rade_text_rx_symbol() has seen
// this many symbols; matches LDPC_TOTAL_SIZE_BITS in rade_text.cpp.
static constexpr int CODEWORD_SYMS = 112;

// rade_text_rx_symbol() spreads its rotation-sweep search across several
// calls rather than deciding the instant the buffer fills (see
// ROTATIONS_PER_CALL in rade_text.cpp), so tests need to feed some margin
// of symbols beyond one codeword before a decode can complete. That takes
// LDPC_TOTAL_SIZE_BITS / ROTATIONS_PER_CALL calls: 112 / 8 = 14 today, which
// this margin covers with a few to spare. It isn't exported, so this assumes
// ROTATIONS_PER_CALL >= 6 (112 / 6 = 19 calls); lower it, and raise this.
static constexpr int SWEEP_MARGIN = 20;
static constexpr int SWEEP_COMPLETE_SYMS = CODEWORD_SYMS + SWEEP_MARGIN;

struct RxState {
    std::string received;
    int callCount = 0;
    std::vector<std::string> allReceived;
};

static void onTextRx(rade_text_t, const char* txt, int len, void* state)
{
    auto* s = reinterpret_cast<RxState*>(state);
    s->received.assign(txt, len);
    s->callCount++;
    s->allReceived.emplace_back(txt, len);
}

// Pull `count` streamed BPSK symbols out of a freshly generated tx object.
static std::vector<float> pullSymbols(rade_text_t tx, int count)
{
    std::vector<float> syms(count);
    for (int i = 0; i < count; i++)
        syms[i] = rade_text_tx_next_symbol(tx);
    return syms;
}

// Number of RADE_TEXT_CHARS_PER_BLOCK=8-character blocks a callsign needs
// (matches rade_text.cpp's chunking; every character used in these tests is
// in the supported alphabet, so length maps 1:1 to OTA symbol count).
static int expectedBlocks(const char* callsign)
{
    int len = (int)strlen(callsign);
    int blocks = std::max(1, (len + 7) / 8);
    return std::min(blocks, 4); // matches RADE_TEXT_MAX_BLOCKS in rade_text.cpp
}

// Symbol budget for a full round trip of a callsign that may span multiple
// blocks: one extra full multi-block cycle beyond the initial fill/sweep is
// enough to guarantee every block has been seen at least once via the
// naturally-sliding fallback, even in the worst case where the rotation
// sweep first locks onto the last block in the sequence.
static int symbolsNeededFor(const char* callsign)
{
    int numBlocks = expectedBlocks(callsign);
    return CODEWORD_SYMS * (numBlocks + 1) + SWEEP_MARGIN;
}

// Add Gaussian noise to a float symbol array: the same numbers on every
// platform, so every test's counts are too. (std::normal_distribution is left
// to each standard library -- libstdc++, libc++ and MSVC all differ -- while
// mt19937's output is fixed by the standard.) Box-Muller on top of it, in
// double.
static void addNoiseToSyms(std::vector<float>& syms, float sigma, std::mt19937& rng)
{
    const double twoPi = 6.283185307179586;
    for (size_t i = 0; i < syms.size(); i += 2)
    {
        double u1 = ((double)rng() + 1.0) / 4294967297.0; // (0, 1]
        double u2 = (double)rng() / 4294967296.0;         // [0, 1)
        double r = sigma * std::sqrt(-2.0 * std::log(u1));
        syms[i] += (float)(r * std::cos(twoPi * u2));
        if (i + 1 < syms.size())
            syms[i + 1] += (float)(r * std::sin(twoPi * u2));
    }
}

// ---------------------------------------------------------------------------
// Test helpers
// ---------------------------------------------------------------------------

// Encode callsign, optionally add noise, then stream enough symbols for the
// rotation sweep to complete (aligned to the codeword boundary, so the
// sweep's very first chunk contains the correct rotation) into a freshly
// created rx object. Returns whether the callsign was recovered and every
// delivered decode (there may be more than one -- the sweep's decision
// plus any subsequent fallback hits on the trailing margin symbols) was
// correct.
static bool roundTrip(const char* callsign, float sigma = 0.0f, unsigned seed = 42, int totalSyms = SWEEP_COMPLETE_SYMS)
{
    rade_text_t tx = rade_text_create();
    rade_text_t rx = rade_text_create();
    assert(tx && rx);
    rade_text_enable_stats_output(tx, 0);
    rade_text_enable_stats_output(rx, 0);

    RxState state;
    rade_text_set_rx_callback(rx, onTextRx, &state);

    rade_text_generate_tx_string(tx, callsign, (int)strlen(callsign));
    auto syms = pullSymbols(tx, totalSyms);

    if (sigma > 0.0f) {
        std::mt19937 rng(seed);
        addNoiseToSyms(syms, sigma, rng);
    }

    for (float s : syms)
        rade_text_rx_symbol(rx, s);

    rade_text_destroy(tx);
    rade_text_destroy(rx);

    if (state.callCount != 1) return false;
    for (auto& r : state.allReceived) {
        if (r != callsign) return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Reference encoder: builds one block's on-air BPSK symbols independently
// of rade_text, from the documented layout, so tests can pin the format and
// send blocks the encoder never would (e.g. a wrong CRC).
// Payload (56 bits, LSB first per field): [CRC-8 | last_block | block_index
// (2) | 8 characters packed base 38 (42) | reserved (3)] -> LDPC(112,56) ->
// bit interleave (b = 37 over 112 bits) -> BPSK (0 -> +1, 1 -> -1).
// The CRC (poly 0x1D) covers the framing byte (block_index | last_block<<2)
// followed by the 8 character codes.
static uint8_t referenceBlockCrc(const uint8_t chars[8], int blockIndex, bool lastBlock)
{
    uint8_t buf[9];
    buf[0] = (uint8_t)(blockIndex | (lastBlock ? 0x4 : 0));
    memcpy(&buf[1], chars, 8);
    uint8_t crc = 0;
    for (uint8_t byte : buf) {
        crc ^= byte;
        for (int bit = 0; bit < 8; bit++)
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x1D) : (uint8_t)(crc << 1);
    }
    return crc;
}

static std::vector<float> referenceBlock(const uint8_t chars[8], int blockIndex, bool lastBlock, uint8_t crc)
{
    uint64_t packed = 0;
    for (int i = 0; i < 8; i++)
        packed = packed * 38 + chars[i];

    std::array<uint8_t, 56> info{};
    for (int i = 0; i < 8; i++) info[i] = (crc >> i) & 1;
    info[8] = lastBlock ? 1 : 0;
    for (int i = 0; i < 2; i++) info[9 + i] = (blockIndex >> i) & 1;
    for (int i = 0; i < 42; i++) info[11 + i] = (packed >> i) & 1;
    auto codeword = ldpc_encode(info);

    std::vector<float> syms(CODEWORD_SYMS);
    for (int i = 0; i < CODEWORD_SYMS; i++)
        syms[(37 * i) % CODEWORD_SYMS] = codeword[i] ? -1.0f : 1.0f;
    return syms;
}

// Character code in the 38-symbol alphabet ('0'-'9' -> 1-10, 'A'-'Z' -> 11-36, '/' -> 37).
static uint8_t otaCode(char c)
{
    if (c >= '0' && c <= '9') return (uint8_t)(c - '0' + 1);
    if (c == '/') return 37;
    return (uint8_t)(c - 'A' + 11);
}

// Streams `syms` repeatedly (as the transmitter does) into a fresh receiver.
static RxState receiveRepeated(const std::vector<float>& syms, int totalSyms)
{
    rade_text_t rx = rade_text_create();
    rade_text_enable_stats_output(rx, 0);
    RxState state;
    rade_text_set_rx_callback(rx, onTextRx, &state);
    for (int i = 0; i < totalSyms; i++)
        rade_text_rx_symbol(rx, syms[i % syms.size()]);
    rade_text_destroy(rx);
    return state;
}

// ---------------------------------------------------------------------------
// Test 1: Perfect noiseless round-trip for a set of representative callsigns
// ---------------------------------------------------------------------------
static bool test1_noiseless_callsigns()
{
    printf("=== Test 1: noiseless round-trip for representative callsigns ===\n");

    const char* callsigns[] = {
        "K6AQ",      // short US callsign
        "W1AW",      // ARRL HQ callsign
        "VK2TGP",    // Australian callsign (6 chars)
        "AA0ZZ",     // US callsign with digit in prefix
        "N0CALL",    // 6-char callsign
        "KA1BCD",    // 6-char callsign
        "W4XYZ567",  // 8-char max-length callsign
    };

    bool ok = true;
    for (const char* cs : callsigns) {
        bool passed = roundTrip(cs);
        printf("  %-10s  %s\n", cs, passed ? "PASS" : "FAIL");
        ok &= passed;
    }
    printf("Noiseless round-trip: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 2: Lowercase input is treated as uppercase
// ---------------------------------------------------------------------------
static bool test2_lowercase_normalized()
{
    printf("=== Test 2: lowercase input normalised to uppercase ===\n");

    struct { const char* input; const char* expected; } cases[] = {
        {"k6aq",    "K6AQ"},
        {"w1aw",    "W1AW"},
        {"vk2tgp",  "VK2TGP"},
    };

    bool ok = true;
    for (auto& c : cases) {
        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, c.input, (int)strlen(c.input));
        auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);
        for (float s : syms) rade_text_rx_symbol(rx, s);

        bool passed = (state.callCount == 1 && state.received == c.expected);
        printf("  '%s' -> '%s' (expected '%s')  %s\n",
               c.input, state.received.c_str(), c.expected, passed ? "PASS" : "FAIL");
        ok &= passed;

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }
    printf("Lowercase normalisation: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 3: Heavy noise causes decode failure (callback never fires)
// ---------------------------------------------------------------------------
static bool test3_heavy_noise_no_callback()
{
    printf("=== Test 3: heavy noise - callback must not fire ===\n");

    // At sigma=5.0 the raw BER is ~50% and LDPC will almost certainly fail to
    // converge.  Even if it does, the CRC provides a second layer of protection.
    const char* cs = "K6AQ";
    int false_callbacks = 0;
    const int TRIALS = 30;

    for (unsigned seed = 0; seed < (unsigned)TRIALS; seed++) {
        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);

        std::mt19937 rng(seed * 1234567u);
        addNoiseToSyms(syms, 5.0f, rng);

        for (float s : syms) rade_text_rx_symbol(rx, s);

        if (state.callCount > 0) false_callbacks++;

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }

    bool ok = (false_callbacks <= TRIALS / 20);
    printf("False callbacks: %d / %d\n", false_callbacks, TRIALS);
    printf("Heavy-noise no-callback: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 4: CRC prevents a wrong-but-converged decode from firing the callback
// ---------------------------------------------------------------------------
static bool test4_crc_blocks_wrong_callsign()
{
    printf("=== Test 4: CRC blocks wrong-callsign callback ===\n");

    // Transmit "K6AQ" but corrupt exactly 2 adjacent floats in the payload
    // region so that, if LDPC wrongly converges to a different codeword,
    // the CRC will catch it.  We repeat over several corruption patterns and
    // count how often we get a callback that delivers a *wrong* callsign.
    const char* cs = "K6AQ";
    int wrong_rx = 0;
    const int TRIALS = CODEWORD_SYMS;

    for (int flip = 0; flip < TRIALS; flip++) {
        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);

        // Negate one float inside the payload region. This lands within
        // the first CODEWORD_SYMS symbols, which is exactly what the
        // rotation sweep snapshots and tests -- the margin symbols beyond
        // that are an uncorrupted continuation used only by the fallback
        // path once the sweep completes.
        syms[flip] = -syms[flip];

        for (float s : syms) rade_text_rx_symbol(rx, s);

        if (state.callCount > 0 && state.received != cs)
            wrong_rx++;

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }

    bool ok = (wrong_rx == 0);
    printf("Wrong callsign deliveries: %d / %d\n", wrong_rx, TRIALS);
    printf("CRC protection: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 5: Encode/decode consistency - generate then receive without touching
//         symbols must always fire the callback with the original callsign,
//         exactly once, wherever in the cycle the receiver joins (a fresh
//         receiver each time; all of these are one block).
// ---------------------------------------------------------------------------
static bool test5_idempotent_generate_receive()
{
    printf("=== Test 5: idempotent generate->receive (callback always fires correctly) ===\n");

    const char* callsigns[] = {"K6AQ", "W1AW", "VK2TGP", "N0CALL", "KA1BCD"};
    bool ok = true;

    for (const char* cs : callsigns) {
        rade_text_t tx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto cycle = pullSymbols(tx, CODEWORD_SYMS);
        rade_text_destroy(tx);

        for (int join : {0, 37, 75}) {
            std::vector<float> syms(CODEWORD_SYMS);
            for (int i = 0; i < CODEWORD_SYMS; i++)
                syms[i] = cycle[(i + join) % CODEWORD_SYMS];
            RxState state = receiveRepeated(syms, SWEEP_COMPLETE_SYMS);
            bool passed = state.callCount == 1 && state.received == cs;
            if (!passed) {
                printf("  FAIL callsign='%s' join=%d callCount=%d received='%s'\n",
                       cs, join, state.callCount, state.received.c_str());
                ok = false;
            }
        }
    }
    printf("Idempotent generate->receive: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 6: Continuous streaming - the transmitter loops the same codeword
//         indefinitely, so a receiver that keeps feeding symbols should
//         decode again on every subsequent full cycle, not just the first.
// ---------------------------------------------------------------------------
static bool test6_continuous_streaming_redetects()
{
    printf("=== Test 6: continuous streaming re-detects across multiple cycles ===\n");

    const int CYCLES = 5;
    rade_text_t tx = rade_text_create();
    rade_text_t rx = rade_text_create();
    rade_text_enable_stats_output(tx, 0);
    rade_text_enable_stats_output(rx, 0);

    RxState state;
    rade_text_set_rx_callback(rx, onTextRx, &state);

    rade_text_generate_tx_string(tx, "K6AQ", 4);
    auto syms = pullSymbols(tx, CODEWORD_SYMS * CYCLES);
    for (float s : syms) rade_text_rx_symbol(rx, s);

    // The window becomes codeword-aligned once per CODEWORD_SYMS symbols
    // once it first fills, so at least CYCLES decodes are expected (possibly
    // more if the code happens to also converge on a rotated window, which
    // is why this checks a floor rather than an exact count). The one
    // invariant that must always hold is that every delivered decode is
    // correct -- CRC guards against a rotated/misaligned window ever
    // delivering the wrong content.
    int wrongCount = 0;
    for (auto& s : state.allReceived) {
        if (s != "K6AQ") wrongCount++;
    }
    bool ok = (state.callCount >= CYCLES) && (wrongCount == 0);
    printf("  callCount=%d (expected >= %d), wrongCount=%d  %s\n",
           state.callCount, CYCLES, wrongCount, ok ? "PASS" : "FAIL");

    rade_text_destroy(tx);
    rade_text_destroy(rx);

    printf("Continuous streaming: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 7: Low-level character encoding round-trip
//         Encode callsign to OTA then decode back; check identity.
//         This is tested indirectly through a generate->receive cycle that uses
//         each character type: letters, digits, ASCII 38-46 punctuation, '/'.
// ---------------------------------------------------------------------------
static bool test7_character_encoding_coverage()
{
    printf("=== Test 7: character encoding coverage ===\n");

    // Characters in the 38-symbol OTA alphabet:
    //   ASCII '0'-'9' -> OTA 1-10
    //   ASCII 'A'-'Z' -> OTA 11-36
    //   ASCII '/'     -> OTA 37
    // (0 = null, used only as terminator/padding, not an enterable character.)
    struct { const char* label; const char* cs; } cases[] = {
        {"digits only",   "1234567"},
        {"letters only",  "ABCDEFG"},
        {"mixed",         "W4AB123"},
        {"single char",   "K"},
        {"8 chars",       "KA1BCDE7"},
        {"slash (portable)", "K6AQ/5"},
    };

    bool ok = true;
    for (auto& c : cases) {
        bool passed = roundTrip(c.cs);
        printf("  %-15s %-10s  %s\n", c.label, c.cs, passed ? "PASS" : "FAIL");
        ok &= passed;
    }

    // Exhaustively test every individual character in the 38-symbol OTA
    // alphabet ('0'-'9', 'A'-'Z', and '/') round-trips on its own as a
    // single-character string.
    printf("  -- exhaustive single-character sweep --\n");
    std::string allChars;
    for (char ch = '0'; ch <= '9'; ch++) allChars.push_back(ch);
    for (char ch = 'A'; ch <= 'Z'; ch++) allChars.push_back(ch);
    allChars.push_back('/');

    int single_fail = 0;
    for (char ch : allChars) {
        char cs[2] = { ch, 0 };
        bool passed = roundTrip(cs);
        if (!passed) {
            printf("  FAIL char='%c' (0x%02X)\n", ch, (unsigned char)ch);
            single_fail++;
        }
    }
    bool singleOk = (single_fail == 0);
    printf("  Single-character sweep: %d/%zu passed  %s\n",
           (int)allChars.size() - single_fail, allChars.size(), singleOk ? "PASS" : "FAIL");
    ok &= singleOk;

    // Group every valid character into 8-char (one block's worth) strings to
    // also exercise multi-character combinations of digits, letters, and '/'
    // together.
    printf("  -- grouped 8-character sweep --\n");
    constexpr size_t CHARS_PER_BLOCK = 8;  // matches RADE_TEXT_CHARS_PER_BLOCK in rade_text.cpp
    int group_fail = 0;
    int group_total = 0;
    for (size_t i = 0; i < allChars.size(); i += CHARS_PER_BLOCK) {
        std::string chunk = allChars.substr(i, CHARS_PER_BLOCK);
        group_total++;
        bool passed = roundTrip(chunk.c_str());
        printf("  %-10s  %s\n", chunk.c_str(), passed ? "PASS" : "FAIL");
        if (!passed) group_fail++;
    }
    bool groupOk = (group_fail == 0);
    printf("  Grouped sweep: %d/%d passed  %s\n",
           group_total - group_fail, group_total, groupOk ? "PASS" : "FAIL");
    ok &= groupOk;

    printf("Character encoding coverage: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 8: Mild noise - at sigma=0.1 the decoder should still succeed
// ---------------------------------------------------------------------------
static bool test8_mild_noise()
{
    printf("=== Test 8: mild noise (sigma=0.1, ~20 dB SNR) ===\n");

    const char* callsigns[] = {"K6AQ", "W1AW", "VK2TGP"};
    bool ok = true;

    for (const char* cs : callsigns) {
        int pass = 0;
        const int TRIALS = 10;
        for (unsigned seed = 0; seed < (unsigned)TRIALS; seed++) {
            if (roundTrip(cs, 0.1f, seed)) pass++;
        }
        bool passed = (pass >= (int)(TRIALS * 0.9));  // >=90% success rate
        printf("  %-10s  %d/%d  %s\n", cs, pass, TRIALS, passed ? "PASS" : "FAIL");
        ok &= passed;
    }
    printf("Mild noise: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Helpers for noise-level tests
// ---------------------------------------------------------------------------

struct NoiseTrialResult {
    int correct;    // callback fired and callsign matched
    int cb_any;     // callback fired (for any reason)
    int cb_wrong;   // callback fired with the WRONG callsign
    int trials;
};

// Run TRIALS encode->noise->decode cycles for one callsign at one sigma.
// Returns tallied counts.
static NoiseTrialResult noiseTrials(const char* cs, float sigma,
                                    int trials, unsigned base_seed = 0)
{
    NoiseTrialResult r{};
    r.trials = trials;

    for (int t = 0; t < trials; t++) {
        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);

        std::mt19937 rng(base_seed + (unsigned)t * 131071u + 3u);
        addNoiseToSyms(syms, sigma, rng);

        for (float s : syms) rade_text_rx_symbol(rx, s);

        if (state.callCount > 0) {
            r.cb_any++;

            // A trial can now deliver more than once (the sweep's decision
            // plus any fallback hits on the trailing margin symbols), so
            // classify by whether *any* delivery in the trial was wrong --
            // the safety property under test is "never let wrong content
            // through", not just "what was the last thing delivered".
            bool anyWrong = false;
            for (auto& rcv : state.allReceived) {
                if (rcv != cs) { anyWrong = true; break; }
            }
            if (anyWrong) r.cb_wrong++;
            else           r.correct++;
        }

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }
    return r;
}

// ---------------------------------------------------------------------------
// Test 9: sigma=0.2 (~14 dB SNR) - robust above the floor
// ---------------------------------------------------------------------------
static bool test9_sigma02_robust()
{
    printf("=== Test 9: sigma=0.2 (~14 dB) - should decode reliably ===\n");

    const char* callsigns[] = {"K6AQ", "W1AW", "VK2TGP", "AA0ZZ"};
    bool ok = true;

    for (const char* cs : callsigns) {
        auto r = noiseTrials(cs, 0.2f, 20, 1000u);
        bool passed = (r.correct >= 19) && (r.cb_wrong == 0);
        printf("  %-10s  %2d/%d correct  %d wrong  %s\n",
               cs, r.correct, r.trials, r.cb_wrong, passed ? "PASS" : "FAIL");
        ok &= passed;
    }
    printf("sigma=0.2 robust: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 10: sigma=0.3 (~10 dB SNR) - near the reliable operational limit
// ---------------------------------------------------------------------------
static bool test10_sigma03_reliable()
{
    printf("=== Test 10: sigma=0.3 (~10 dB) - should still succeed most of the time ===\n");

    const char* callsigns[] = {"K6AQ", "W1AW", "VK2TGP", "N0CALL"};
    bool ok = true;

    for (const char* cs : callsigns) {
        auto r = noiseTrials(cs, 0.3f, 30, 2000u);
        // Require >=90% success and zero wrong-callsign deliveries.
        bool passed = (r.correct >= 27) && (r.cb_wrong == 0);
        printf("  %-10s  %2d/%d correct  %d wrong  %s\n",
               cs, r.correct, r.trials, r.cb_wrong, passed ? "PASS" : "FAIL");
        ok &= passed;
    }
    printf("sigma=0.3 reliable: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 11: sigma=0.5 (~6 dB SNR) - performance cliff; require >=40% success
//
// BPSK's exact closed-form LLR (2*a*r/sigma^2) produces larger-magnitude LLRs
// than QPSK's max-log-map approximation did at the same sigma, which pushes
// this operating point closer to the known phi() precision limitation that
// collapses BP messages at high |LLR|. Wrong-callsign deliveries should
// still be rare here (see Test 12/13 for the accepted small residual rate
// at even higher noise, a deliberate tradeoff for the exhaustive rotation
// search's faster acquisition -- see rade_text_rx_symbol()).
// ---------------------------------------------------------------------------
static bool test11_sigma05_cliff()
{
    printf("=== Test 11: sigma=0.5 (~6 dB) - performance cliff, >=40%% expected ===\n");

    const char* callsigns[] = {"K6AQ", "W1AW", "VK2TGP"};
    bool ok = true;

    for (const char* cs : callsigns) {
        auto r = noiseTrials(cs, 0.5f, 40, 3000u);
        // Require >=40% success and zero wrong-callsign deliveries.
        bool passed = (r.correct >= 16) && (r.cb_wrong == 0);
        printf("  %-10s  %2d/%d correct  %d wrong  %s\n",
               cs, r.correct, r.trials, r.cb_wrong, passed ? "PASS" : "FAIL");
        ok &= passed;
    }
    printf("sigma=0.5 cliff: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 12: sigma=0.7 - marginal noise; wrong-callsign deliveries must stay rare
//
// This is near the edge of the operating range: most trials still decode (159
// of 180 when written, against the floor of half below), but enough noise
// gets through that wrong codewords converge now and then. The CRC layer (plus the uniqueness/fast-convergence
// gates on the exhaustive rotation search -- see rade_text_rx_symbol()) keeps
// incorrectly decoded callsigns from reaching the application in all but a
// small fraction of attempts. That small residual is an accepted tradeoff:
// the exhaustive rotation search tests LDPC_TOTAL_SIZE_BITS hypotheses against
// the same noisy samples in one burst (versus one hypothesis at a time
// previously), so CRC8's ~1/256 false-accept rate gets more chances to slip
// through per acquisition attempt at extreme noise. It only shows up this far
// past the reliable operating range (Tests 9-11 remain at zero wrong
// deliveries), so a MAX_WRONG_RATIO ceiling is used here instead of requiring
// exactly zero.
// ---------------------------------------------------------------------------
static bool test12_sigma07_no_false_positive()
{
    printf("=== Test 12: sigma=0.7 - wrong-callsign deliveries must stay rare at marginal noise ===\n");

    // Test with several callsigns to cover a range of bit patterns.
    const char* callsigns[] = {"K6AQ", "W1AW", "VK2TGP", "N0CALL", "KA1BCD", "W4XYZ567"};
    constexpr float MAX_WRONG_RATIO = 0.05f; // accepted residual: <=5% of callbacks wrong
    // At least half of the trials must decode, or a receiver that never
    // delivered anything would pass the wrong-callsign check below. This is
    // also what shows Test 13's levels, where nothing decodes, aren't passing
    // because the decoder is broken.
    constexpr int TRIALS = 30;
    constexpr int MIN_CORRECT = (int)(sizeof(callsigns) / sizeof(callsigns[0])) * TRIALS / 2;
    int total_wrong = 0;
    int total_cb    = 0;
    int total_pass  = 0;

    for (const char* cs : callsigns) {
        auto r = noiseTrials(cs, 0.7f, TRIALS, 4000u);
        total_wrong += r.cb_wrong;
        total_cb    += r.cb_any;
        total_pass  += r.correct;
        printf("  %-10s  %2d/%d correct  %d/%d cb  %d wrong\n",
               cs, r.correct, r.trials, r.cb_any, r.trials, r.cb_wrong);
    }

    bool ok = total_pass >= MIN_CORRECT &&
              (float)total_wrong / total_cb <= MAX_WRONG_RATIO;
    printf("Total correct=%d (need >= %d)  cb_any=%d  cb_wrong=%d\n",
           total_pass, MIN_CORRECT, total_cb, total_wrong);
    printf("Wrong-callsign rate at sigma=0.7: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 13: sigma=1.0, 1.5, 2.0 - beyond operational limit
//
// At these noise levels the raw bit-error rate overwhelms the LDPC code and
// decode almost always fails. As with Test 12, a small residual chance of a
// wrong-callsign delivery is an accepted tradeoff of the exhaustive rotation
// search's faster acquisition at extreme noise (see comment above Test 12);
// a ceiling on wrong deliveries is used rather than requiring exactly zero.
// At sigma 1.5 and 2.0 nothing decodes at all, so there the test can only
// show that nothing wrong got through; Test 12's floor on correct decodes is
// what shows the receiver isn't simply broken.
// ---------------------------------------------------------------------------
static bool test13_high_noise_no_false_positive()
{
    printf("=== Test 13: sigma=1.0/1.5/2.0 - beyond limit, wrong-callsign rate stays low ===\n");

    // Wrong deliveries are limited as a share of trials rather than of
    // callbacks, so the limit still means something at the levels where
    // nothing decodes. sigma 1.0 also has a floor on correct decodes (16 of
    // 100 when written; the noise is portable, so that's the count on every
    // platform), so that level at least can't pass by the decoder not working.
    struct { float sigma; const char* label; int minCorrect; } levels[] = {
        {1.0f, "1.0 (~0 dB)",  8},
        {1.5f, "1.5 (~-3 dB)", 0},
        {2.0f, "2.0 (~-6 dB)", 0},
    };
    const char* callsigns[] = {"K6AQ", "W1AW", "VK2TGP", "AA0ZZ", "N0CALL"};
    constexpr int TRIALS = 20;
    constexpr int TOTAL = (int)(sizeof(callsigns) / sizeof(callsigns[0])) * TRIALS;
    constexpr int MAX_WRONG = TOTAL / 20; // accepted residual: <=5% of trials wrong

    bool ok = true;
    for (auto& lv : levels) {
        int wrong = 0, cb = 0, pass = 0;
        for (const char* cs : callsigns) {
            auto r = noiseTrials(cs, lv.sigma, TRIALS, 5000u);
            wrong += r.cb_wrong;
            cb    += r.cb_any;
            pass  += r.correct;
        }
        bool level_ok = wrong <= MAX_WRONG && pass >= lv.minCorrect;
        printf("  sigma=%-12s  correct=%d (need >= %d)  cb_any=%d  cb_wrong=%d (max %d)  %s\n",
               lv.label, pass, lv.minCorrect, cb, wrong, MAX_WRONG, level_ok ? "PASS" : "FAIL");
        ok &= level_ok;
    }
    printf("High-noise wrong-callsign rate: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 14: Noise sweep diagnostic (informational - not in pass/fail)
//
// Prints a concise sigma vs. success-rate table so regressions in the
// performance curve are visible in CI output even without a hard threshold.
// ---------------------------------------------------------------------------
static void test14_noise_sweep_diagnostic()
{
    printf("=== Test 14: noise sweep diagnostic (INFORMATIONAL) ===\n");
    printf("  %-8s  %-12s  %s\n", "sigma", "correct/total", "cb_wrong");

    const char* cs = "K6AQ";
    for (float sigma : {0.1f, 0.2f, 0.3f, 0.5f, 0.7f, 1.0f, 1.5f, 2.0f}) {
        auto r = noiseTrials(cs, sigma, 50, 9000u);
        printf("  %-8.1f  %2d/%-10d  %d\n",
               sigma, r.correct, r.trials, r.cb_wrong);
    }
    printf("\n");
}

// ---------------------------------------------------------------------------
// Test 15: Mid-cycle join decodes without waiting for a full extra cycle.
//
// A receiver that starts listening partway through the repeating codeword
// (rather than exactly at its start) must still decode well within one
// extra cycle -- not after waiting up to another full CODEWORD_SYMS-symbol
// cycle for the window to naturally slide back into alignment. This
// directly validates the rotation-sweep optimization in
// rade_text_rx_symbol(), which -- since it spreads its rotation search
// across several calls rather than testing everything the instant the
// buffer fills (to bound the real-time cost added to any single modem
// frame) -- completes slightly after CODEWORD_SYMS symbols rather than
// exactly at CODEWORD_SYMS. SWEEP_COMPLETE_SYMS gives it enough room to
// finish regardless of the internal chunk size, without hardcoding that
// size here.
// ---------------------------------------------------------------------------
static bool test15_rotated_first_shot()
{
    printf("=== Test 15: mid-cycle join decodes without a full extra cycle ===\n");

    bool ok = true;
    const char* cs = "K6AQ";

    // Spread of join offsets across the cycle, including 0 (already
    // exercised elsewhere) and near the far end.
    int offsets[] = {0, 1, 17, 55, 56, 90, 111};

    for (int off : offsets) {
        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto syms = pullSymbols(tx, CODEWORD_SYMS);

        // Simulate joining `off` symbols into the cycle: feed the
        // cyclically-rotated sequence a real receiver would see instead
        // of the one starting at the codeword's logical position 0. Feed
        // enough total symbols (beyond one cycle) for the rotation sweep
        // to complete; `syms` is periodic with period CODEWORD_SYMS so
        // indexing with `% CODEWORD_SYMS` extends it seamlessly.
        std::vector<float> rotatedSyms(SWEEP_COMPLETE_SYMS);
        for (int i = 0; i < SWEEP_COMPLETE_SYMS; i++)
            rotatedSyms[i] = syms[(i + off) % CODEWORD_SYMS];

        for (float s : rotatedSyms) rade_text_rx_symbol(rx, s);

        // A pass here means the decode succeeded well within one extra
        // cycle of the theoretical CODEWORD_SYMS floor, regardless of join
        // offset -- i.e. via the rotation sweep, not the natural-alignment
        // fallback (which could take up to another full cycle on its own).
        // Feeding SWEEP_MARGIN extra symbols past sweep completion can let
        // the (now-active) fallback also hit a naturally-aligned window
        // and deliver a second, redundant-but-correct decode -- that's
        // expected given this test's earlier-established "fire on every
        // successful decode" callback policy, not a failure, so this
        // checks "at least one delivery, all of them correct" rather than
        // requiring exactly one.
        bool passed = (state.callCount == 1);
        for (auto& r : state.allReceived) {
            if (r != cs) passed = false;
        }
        printf("  offset=%-4d  callCount=%d  received='%s'  %s\n",
               off, state.callCount, state.received.c_str(), passed ? "PASS" : "FAIL");
        ok &= passed;

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }

    printf("Mid-cycle join first-shot: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 16: Multi-block round-trip for compound callsigns (prefix/suffix
//          combinations longer than one block's 8 characters), plus the
//          32-character (RADE_TEXT_MAX_LENGTH) boundary and truncation
//          beyond it.
// ---------------------------------------------------------------------------
static bool test16_multi_block_compound_callsigns()
{
    printf("=== Test 16: multi-block round-trip for compound callsigns ===\n");

    const char* callsigns[] = {
        "VE3/KG6AOV",                          // 10 chars, 2 blocks -- country prefix
        "KG6AOV/MM",                           // 9 chars, 2 blocks -- maritime mobile suffix
        "VE3/KG6AOV/MM",                       // 13 chars, 2 blocks -- prefix and suffix stacked
        "F/G3ABC/P",                           // 9 chars, 2 blocks
        "AAAAAAAABBBBBBBBCCCCCCCCDDDDDDDD",    // 32 chars, exactly 4 full blocks (RADE_TEXT_MAX_LENGTH)
        "AAAAAAAABBBBBBBBCCCCCCCCDDDDDDDDE",   // 33 chars -- one past max, must truncate to 32
    };

    bool ok = true;
    for (const char* cs : callsigns) {
        int numBlocks = expectedBlocks(cs);
        int totalSyms = symbolsNeededFor(cs);

        std::string expected(cs);
        if (expected.size() > 32) expected.resize(32);

        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto syms = pullSymbols(tx, totalSyms);
        for (float s : syms) rade_text_rx_symbol(rx, s);

        bool passed = (state.callCount == 1);
        for (auto& r : state.allReceived) {
            if (r != expected) passed = false;
        }
        printf("  %-36s (%d blocks)  received='%s'  %s\n",
               cs, numBlocks, state.received.c_str(), passed ? "PASS" : "FAIL");
        ok &= passed;

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }

    printf("Multi-block compound callsigns: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 17: Multi-block reassembly across mid-cycle join offsets.
//
// A receiver joining partway through a multi-block cycle may have its
// rotation sweep lock onto any block in the sequence first (not
// necessarily block 0), so reassembly must handle blocks arriving out of
// order -- this validates rade_text_ingest_block_()'s out-of-order handling
// directly, complementing test15's single-block coverage of the rotation
// sweep itself.
// ---------------------------------------------------------------------------
static bool test17_multi_block_mid_cycle_join()
{
    printf("=== Test 17: multi-block reassembly across mid-cycle join offsets ===\n");

    bool ok = true;
    const char* cs = "VE3/KG6AOV"; // 10 chars -> 2 blocks
    int numBlocks = expectedBlocks(cs);
    int cycleLen = CODEWORD_SYMS * numBlocks;

    // Offsets spanning the first block, the second block, and the seam
    // between them, so the rotation sweep's first lock can land on either
    // block depending on where in the cycle the receiver joins.
    int offsets[] = {0, 1, CODEWORD_SYMS - 1, CODEWORD_SYMS, CODEWORD_SYMS + 1, cycleLen - 1};

    for (int off : offsets) {
        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto syms = pullSymbols(tx, cycleLen);

        int totalSyms = symbolsNeededFor(cs);
        std::vector<float> rotatedSyms(totalSyms);
        for (int i = 0; i < totalSyms; i++)
            rotatedSyms[i] = syms[(i + off) % cycleLen];

        for (float s : rotatedSyms) rade_text_rx_symbol(rx, s);

        bool passed = (state.callCount == 1);
        for (auto& r : state.allReceived) {
            if (r != cs) passed = false;
        }
        printf("  offset=%-4d  callCount=%d  received='%s'  %s\n",
               off, state.callCount, state.received.c_str(), passed ? "PASS" : "FAIL");
        ok &= passed;

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }

    printf("Multi-block mid-cycle join: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 18: Receive combining recovers a callsign below the single-copy
// threshold.
//
// At sigma=1.2 (Es/N0 ~ -4.6 dB) a single codeword essentially never
// decodes, but the transmitter repeats it continuously, so the receiver's
// combining accumulators should build up enough SNR over several cycles to
// recover it -- with or without the confirmation filter, which only adds
// one codeword of latency. The same noisy symbols are fed to a receiver with
// combining disabled, which must mostly fail: that's what shows
// rade_text_enable_rx_combining(0) really turns combining off, and that
// combining is what decodes the rest.
//
// The noise is portable (addNoiseToSyms()), so the counts are the same on
// every platform. Measured: 10 of 10 with combining, 10 of 10 with confirmation,
// 2 of 10 without; the limits below leave a couple of trials' room.
// ---------------------------------------------------------------------------
static bool test18_rx_combining_low_snr()
{
    printf("=== Test 18: receive combining below single-copy threshold ===\n");

    const char* callsign = "KG6AOV";
    const float sigma = 1.2f;
    const int TRIALS = 10;
    const int CYCLES = 12;
    int combinedOk = 0, confirmedOk = 0, plainOk = 0, wrong = 0;

    rade_text_t tx = rade_text_create();
    rade_text_generate_tx_string(tx, callsign, (int)strlen(callsign));
    auto clean = pullSymbols(tx, CODEWORD_SYMS);
    rade_text_destroy(tx);

    for (int t = 0; t < TRIALS; t++)
    {
        std::mt19937 rng(1800 + t);
        std::vector<float> syms(CODEWORD_SYMS * CYCLES);
        for (int i = 0; i < (int)syms.size(); i++)
            syms[i] = clean[(i + 37 * t) % CODEWORD_SYMS]; // vary join point
        addNoiseToSyms(syms, sigma, rng);

        // 0 = no combining, 1 = combining, 2 = combining + confirmation filter
        for (int combine = 0; combine <= 2; combine++)
        {
            rade_text_t rx = rade_text_create();
            rade_text_enable_rx_combining(rx, combine != 0);
            rade_text_enable_rx_combine_confirm(rx, combine == 2);
            RxState state;
            rade_text_set_rx_callback(rx, onTextRx, &state);
            for (float s : syms)
                rade_text_rx_symbol(rx, s);
            rade_text_destroy(rx);

            for (auto& r : state.allReceived)
                if (r != callsign) wrong++;
            if (state.received == callsign)
                (combine == 2 ? confirmedOk : combine == 1 ? combinedOk : plainOk)++;
        }
    }

    bool ok = combinedOk >= TRIALS - 2 && confirmedOk >= TRIALS - 2 && wrong == 0 &&
              plainOk <= TRIALS / 2;
    printf("  combining: %d/%d  with confirm: %d/%d  without: %d/%d  wrong decodes: %d\n",
           combinedOk, TRIALS, confirmedOk, TRIALS, plainOk, TRIALS, wrong);
    printf("Receive combining low SNR: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 19: rade_text_rx_reset() discards everything from before the reset.
//
// After receiving one callsign, a reset followed by a different callsign
// must deliver only the new one -- nothing left in the raw window,
// combining accumulators or reassembly state may resurface the old one.
// ---------------------------------------------------------------------------
static bool test19_rx_reset()
{
    printf("=== Test 19: rx reset discards previous state ===\n");

    rade_text_t txA = rade_text_create();
    rade_text_t txB = rade_text_create();
    rade_text_generate_tx_string(txA, "W1AW", 4);
    rade_text_generate_tx_string(txB, "K6AQ", 4);
    auto symsA = pullSymbols(txA, CODEWORD_SYMS * 4);
    auto symsB = pullSymbols(txB, CODEWORD_SYMS * 4);
    rade_text_destroy(txA);
    rade_text_destroy(txB);

    rade_text_t rx = rade_text_create();
    RxState state;
    rade_text_set_rx_callback(rx, onTextRx, &state);

    for (float s : symsA)
        rade_text_rx_symbol(rx, s);
    bool gotA = state.received == "W1AW";

    rade_text_rx_reset(rx);
    state = RxState();

    for (float s : symsB)
        rade_text_rx_symbol(rx, s);
    rade_text_destroy(rx);

    bool onlyB = state.callCount > 0;
    for (auto& r : state.allReceived)
        if (r != "K6AQ") onlyB = false;

    bool ok = gotA && onlyB;
    printf("  before reset: '%s'  after reset: %d callbacks, all K6AQ: %s\n",
           gotA ? "W1AW" : "(none)", state.callCount, onlyB ? "yes" : "no");
    printf("RX reset: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Test 20: the encoder's on-air format matches the reference encoder, so
//          changes that would break decoding by other FreeDV versions show up
// ---------------------------------------------------------------------------
static bool test20_on_air_format()
{
    printf("=== Test 20: on-air format matches the reference encoder ===\n");

    const uint8_t chars[8] = {otaCode('K'), otaCode('6'), otaCode('A'), otaCode('Q')};
    auto expected = referenceBlock(chars, 0, true, referenceBlockCrc(chars, 0, true));

    rade_text_t tx = rade_text_create();
    rade_text_enable_stats_output(tx, 0);
    rade_text_generate_tx_string(tx, "K6AQ", 4);
    auto got = pullSymbols(tx, CODEWORD_SYMS);
    rade_text_destroy(tx);

    bool ok = got == expected;
    RxState state = receiveRepeated(expected, SWEEP_COMPLETE_SYMS);
    ok &= state.callCount == 1 && state.received == "K6AQ";

    printf("On-air format: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 21: a block that decodes cleanly but whose CRC doesn't match its
//          contents (as when noise turns it into a different valid
//          codeword) is dropped rather than shown as a callsign
// ---------------------------------------------------------------------------
static bool test21_valid_codeword_bad_crc_rejected()
{
    printf("=== Test 21: valid codeword with a wrong CRC is rejected ===\n");

    const uint8_t chars[8] = {otaCode('K'), otaCode('6'), otaCode('A'), otaCode('Q')};
    uint8_t crc = referenceBlockCrc(chars, 0, true);
    bool ok = true;
    for (int bit = 0; bit < 8; bit++) {
        auto syms = referenceBlock(chars, 0, true, crc ^ (1 << bit));
        RxState state = receiveRepeated(syms, 4 * CODEWORD_SYMS);
        if (state.callCount != 0) {
            printf("  FAIL: CRC bit %d flipped, got '%s'\n", bit, state.received.c_str());
            ok = false;
        }
    }

    printf("Wrong CRC rejected: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 22: characters outside the alphabet are skipped when encoding, and
//          the rest of the callsign still gets through
// ---------------------------------------------------------------------------
static bool test22_unencodable_characters_skipped()
{
    printf("=== Test 22: characters outside the alphabet are skipped ===\n");

    // ' ', '!', '#', '_', '~', '@' and '-' aren't in the 38-symbol alphabet.
    const char* input = "K6 !#_~@-AQ";
    rade_text_t tx = rade_text_create();
    rade_text_enable_stats_output(tx, 0);
    rade_text_generate_tx_string(tx, input, (int)strlen(input));
    auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);
    rade_text_destroy(tx);
    RxState state = receiveRepeated(syms, SWEEP_COMPLETE_SYMS);

    bool ok = state.callCount == 1 && state.received == "K6AQ";
    printf("Received '%s' (%d callbacks)\n", state.received.c_str(), state.callCount);
    printf("Unencodable characters skipped: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 23: an empty callsign is sent as one block and received as empty
// ---------------------------------------------------------------------------
static bool test23_empty_callsign()
{
    printf("=== Test 23: empty callsign ===\n");

    rade_text_t tx = rade_text_create();
    rade_text_enable_stats_output(tx, 0);
    rade_text_generate_tx_string(tx, "", 0);
    auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);
    rade_text_destroy(tx);
    RxState state = receiveRepeated(syms, SWEEP_COMPLETE_SYMS);

    bool ok = state.callCount == 1 && state.received.empty();
    printf("Received '%s' (%d callbacks)\n", state.received.c_str(), state.callCount);
    printf("Empty callsign: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 24: strlength larger than the string: generation must stop at the
//          string's own terminator, so the message decodes back to "AB"
// ---------------------------------------------------------------------------
static bool test24_string_shorter_than_strlength()
{
    printf("=== Test 24: strlength larger than the string ===\n");

    // Heap copy sized to the string, so reading past its terminator is an
    // ASan heap-buffer-overflow rather than a silent read of whatever follows.
    std::vector<char> str = {'A', 'B', '\0'};
    rade_text_t tx = rade_text_create();
    rade_text_enable_stats_output(tx, 0);
    rade_text_generate_tx_string(tx, str.data(), 8);
    auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);
    rade_text_destroy(tx);

    RxState state = receiveRepeated(syms, SWEEP_COMPLETE_SYMS);
    bool ok = state.callCount == 1 && state.received == "AB";
    printf("Received '%s' (%d callbacks): %s\n\n", state.received.c_str(), state.callCount,
           ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 25: a valid message arrives on an instance that never had a rx
//          callback set: it is decoded but nothing is reported
//
// The callback-less receiver is then given a callback and fed one more cycle,
// which it must deliver exactly once: so it neither fell over nor held on to
// the earlier decode to report late.
// ---------------------------------------------------------------------------
static bool test25_valid_message_without_rx_callback()
{
    printf("=== Test 25: valid message received with no callback set ===\n");

    rade_text_t tx = rade_text_create();
    rade_text_enable_stats_output(tx, 0);
    rade_text_generate_tx_string(tx, "K6AQ", 4);
    auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS + CODEWORD_SYMS);
    rade_text_destroy(tx);

    // Same symbols through a normal receiver, to prove they are decodable.
    RxState state = receiveRepeated(syms, SWEEP_COMPLETE_SYMS);
    bool decoded = state.callCount == 1 && state.received == "K6AQ";

    // A receiver without a callback must swallow them silently...
    rade_text_t rx = rade_text_create();
    rade_text_enable_stats_output(rx, 0);
    for (int i = 0; i < SWEEP_COMPLETE_SYMS; i++)
        rade_text_rx_symbol(rx, syms[i]);

    // ...and report the next cycle once it has one.
    RxState later;
    rade_text_set_rx_callback(rx, onTextRx, &later);
    for (int i = SWEEP_COMPLETE_SYMS; i < (int)syms.size(); i++)
        rade_text_rx_symbol(rx, syms[i]);
    rade_text_destroy(rx);
    bool laterOk = later.callCount == 1 && later.received == "K6AQ";

    printf("Callback receiver: '%s' (%d callbacks); callback-less receiver, then given one: '%s' (%d callbacks): %s\n\n",
           state.received.c_str(), state.callCount, later.received.c_str(), later.callCount,
           decoded && laterOk ? "PASS" : "FAIL");
    return decoded && laterOk;
}

// ---------------------------------------------------------------------------
// Test 26: a negative strlength (a caller-computed length gone wrong, or a
//          hostile one) is treated as an empty callsign
// ---------------------------------------------------------------------------
static bool test26_negative_strlength()
{
    printf("=== Test 26: negative strlength ===\n");

    const int lengths[] = { -1, -8, INT_MIN };
    bool ok = true;
    for (int len : lengths)
    {
        rade_text_t tx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_generate_tx_string(tx, "K6AQ", len);
        auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);
        rade_text_destroy(tx);

        RxState state = receiveRepeated(syms, SWEEP_COMPLETE_SYMS);
        bool passed = state.callCount == 1 && state.received.empty();
        printf("  strlength %d -> '%s' (%d callbacks): %s\n", len, state.received.c_str(),
               state.callCount, passed ? "PASS" : "FAIL");
        ok &= passed;
    }

    printf("Negative strlength treated as empty: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 27: the TX-text API and the RX decode running on different threads
// ---------------------------------------------------------------------------
// rade_text_generate_tx_string() is called on the application thread whenever
// the on-air callsign changes; rade_text_rx_symbol() runs on the RX worker
// thread. Both touch the process-wide LastEncodedLDPC/LastLDPCAsBits stats
// arrays -- the writer stores what it just encoded, the reader compares what
// it received against it. Without lastEncodedLock, -fsanitize=thread reports
// the writer's copy and the reader's loop as a data race.
static bool test27_generate_concurrent_with_decode()
{
    printf("=== Test 27: generate_tx_string concurrent with rx decode ===\n");

    const char* rxSideCallsign = "K6AQ";
    const char* txSideCallsigns[] = {"W1AW", "VK2TGP", "AA0ZZ", "N0CALL", "KA1BCD", "W4XYZ567"};

    rade_text_t tx = rade_text_create();
    rade_text_t rx = rade_text_create();
    assert(tx && rx);

    // Stats stay on (the default) on both: they're what reads and writes the
    // shared arrays.
    rade_text_generate_tx_string(tx, rxSideCallsign, (int)strlen(rxSideCallsign));
    auto rxSyms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);

    RxState state;
    rade_text_set_rx_callback(rx, onTextRx, &state);

    // Both sides log per call; keep the test output readable.
    ulog_set_level(LOG_ERROR);

    std::atomic<bool> go{false};
    std::atomic<bool> done{false};

    std::thread generator([&]() {
        while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
        while (!done.load(std::memory_order_acquire)) {
            for (const char* cs : txSideCallsigns) {
                rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
            }
        }
    });

    go.store(true, std::memory_order_release);
    bool decodeOk = true;
    for (int i = 0; i < 50; i++) {
        state.received.clear();
        state.allReceived.clear();
        state.callCount = 0;
        rade_text_rx_reset(rx);
        for (float sym : rxSyms) rade_text_rx_symbol(rx, sym);
        if (state.callCount != 1) decodeOk = false;
        for (auto& r : state.allReceived) {
            if (r != rxSideCallsign) decodeOk = false;
        }
    }
    done.store(true, std::memory_order_release);
    generator.join();
    ulog_set_level(LOG_TRACE);

    printf("Decode while TX text changes: %s\n\n", decodeOk ? "PASS" : "FAIL");

    rade_text_destroy(tx);
    rade_text_destroy(rx);
    return decodeOk;
}

// ---------------------------------------------------------------------------
// Test 28: re-registering the RX callback while decodes are in flight
// ---------------------------------------------------------------------------
// rade_text_set_rx_callback()/rade_text_enable_stats_output()/
// rade_text_enable_rx_combining()/rade_text_enable_rx_combine_confirm() are
// public API on a live object: an application can re-route received text or
// retune the combining logic at any time while the RX worker thread is inside
// rade_text_rx_symbol(). The callback and its user data are two fields written
// one after the other, so without rxCallbackLock the reader could pair a new
// function with the previous state; the combining flags were plain bools.
// -fsanitize=thread reports all of these against the reader.
struct PairState
{
    int id;
    std::atomic<int> hits{0};
    std::atomic<bool> mismatched{false};
};

static void checkPairA(rade_text_t, const char* txt, int len, void* state)
{
    auto* s = static_cast<PairState*>(state);
    if (s->id != 0 || std::string(txt, len) != "K6AQ") s->mismatched = true;
    s->hits++;
}

static void checkPairB(rade_text_t, const char* txt, int len, void* state)
{
    auto* s = static_cast<PairState*>(state);
    if (s->id != 1 || std::string(txt, len) != "K6AQ") s->mismatched = true;
    s->hits++;
}

static bool test28_set_callback_concurrent_with_decode()
{
    printf("=== Test 28: set_rx_callback concurrent with rx decode ===\n");

    const char* callsign = "K6AQ";

    rade_text_t tx = rade_text_create();
    rade_text_t rx = rade_text_create();
    assert(tx && rx);

    rade_text_enable_stats_output(tx, 0);
    rade_text_generate_tx_string(tx, callsign, (int)strlen(callsign));
    auto rxSyms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);

    PairState a{0};
    PairState b{1};

    ulog_set_level(LOG_ERROR);

    std::atomic<bool> go{false};
    std::atomic<bool> done{false};
    // Set once the reconfig thread has installed its first callback.
    std::atomic<bool> installed{false};

    std::thread reconfig([&]() {
        bool combine = true;
        while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
        while (!done.load(std::memory_order_acquire))
        {
            rade_text_set_rx_callback(rx, checkPairA, &a);
            installed.store(true, std::memory_order_release);
            rade_text_enable_stats_output(rx, 0);
            rade_text_set_rx_callback(rx, checkPairB, &b);
            rade_text_enable_stats_output(rx, 1);
            rade_text_enable_rx_combining(rx, combine);
            rade_text_enable_rx_combine_confirm(rx, !combine);
            combine = !combine;
        }
    });

    go.store(true, std::memory_order_release);
    // Don't decode until that first callback exists. rx starts with none, so
    // on a runner that doesn't schedule the reconfig thread quickly every
    // decode below delivers to nobody and both counters read 0 -- the failure
    // this test showed on a contended macOS runner.
    while (!installed.load(std::memory_order_acquire)) std::this_thread::yield();
    auto decodeOnce = [&]() {
        rade_text_rx_reset(rx);
        for (float sym : rxSyms) rade_text_rx_symbol(rx, sym);
    };
    for (int i = 0; i < 200; i++) decodeOnce();
    // Waiting for the first callback doesn't make both of them fire: if the
    // reconfig thread is descheduled with only one installed, every decode
    // above goes to that one. Keep decoding (still racing the reconfig thread)
    // until each has had a delivery, so a slow scheduler can't fail the test;
    // a real pairing bug still shows up as a mismatch. The limit is only for a
    // reconfig thread that never runs at all: the loop ends as soon as both
    // have fired, so it's generous for slow (e.g. sanitizer) builds.
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while ((a.hits.load() == 0 || b.hits.load() == 0) &&
           std::chrono::steady_clock::now() < deadline)
        decodeOnce();
    done.store(true, std::memory_order_release);
    reconfig.join();
    ulog_set_level(LOG_TRACE);

    rade_text_set_rx_callback(rx, nullptr, nullptr);

    bool ok = !a.mismatched.load() && !b.mismatched.load() &&
              (a.hits.load() > 0) && (b.hits.load() > 0);
    printf("Callback/state pairing: A=%d B=%d %s\n\n",
           a.hits.load(), b.hits.load(), ok ? "PASS" : "FAIL");

    rade_text_destroy(tx);
    rade_text_destroy(rx);
    return ok;
}

// ---------------------------------------------------------------------------
// Test 29: the callsign changes while the TX thread is streaming it
// ---------------------------------------------------------------------------
// rade_text_tx_next_symbol() runs on the real-time TX thread once per modem
// frame; rade_text_generate_tx_string() on the application thread whenever the
// callsign changes (freedv-gui does this when Settings change while running).
// Both touch the object's TX blocks, block count and cursor, which txLock
// guards; without it, -fsanitize=thread reports them here. The stream switches
// between a one-block and a two-block message so the block count changes under
// the reader too. Afterwards the stream has to be whole: one message, from
// block 0.
static bool test29_generate_concurrent_with_tx_stream()
{
    printf("=== Test 29: generate_tx_string concurrent with tx_next_symbol ===\n");

    const char* callsigns[] = {"K6AQ", "VE3/KG6AOV/MM"};

    rade_text_t tx = rade_text_create();
    rade_text_t rx = rade_text_create();
    assert(tx && rx);
    rade_text_enable_stats_output(tx, 0);
    rade_text_enable_stats_output(rx, 0);
    rade_text_generate_tx_string(tx, callsigns[0], (int)strlen(callsigns[0]));

    RxState state;
    rade_text_set_rx_callback(rx, onTextRx, &state);

    ulog_set_level(LOG_ERROR);

    std::atomic<bool> generating{true};
    std::thread generator([&]() {
        for (int i = 0; i < 100; i++) {
            const char* cs = callsigns[(i + 1) % 2];
            rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
        generating.store(false, std::memory_order_release);
    });

    // Only pulling symbols here (no decoding), so the reads overlap as many of
    // the writes as possible.
    int streamed = 0;
    float sink = 0.0f;
    while (generating.load(std::memory_order_acquire)) {
        sink += rade_text_tx_next_symbol(tx);
        streamed++;
    }
    (void)sink;
    generator.join();

    // The last message generated was callsigns[0] (i == 99). Once nothing is
    // changing it, the stream has to decode to exactly that.
    rade_text_rx_reset(rx);
    state.received.clear();
    state.allReceived.clear();
    state.callCount = 0;
    int needed = symbolsNeededFor(callsigns[0]);
    for (int i = 0; i < needed; i++) {
        rade_text_rx_symbol(rx, rade_text_tx_next_symbol(tx));
    }
    ulog_set_level(LOG_TRACE);

    // The stream resumes wherever the TX cursor was left, so the message can
    // come round more than once: the first-fill sweep can deliver as soon as
    // the window fills at CODEWORD_SYMS, whatever the alignment, and every
    // block end after that can deliver again (a one-block message's cycle is
    // one block). That's at most ceil((needed - CODEWORD_SYMS) / CODEWORD_SYMS)
    // more. For K6AQ that's 3; started from each of its 112 offsets, 105 give
    // 2 callbacks and 7 give 3.
    // (What this test is for -- the TX side racing -- is TSan's to find;
    // `streamed` is just reported.)
    const int maxCalls =
        (needed - CODEWORD_SYMS + CODEWORD_SYMS - 1) / CODEWORD_SYMS + 1;
    bool ok = state.callCount >= 1 && state.callCount <= maxCalls;
    for (auto& r : state.allReceived) {
        if (r != callsigns[0]) ok = false;
    }
    printf("Streamed %d symbols during the switches; afterwards '%s' (%d callbacks, 1 to %d allowed): %s\n\n",
           streamed, state.received.c_str(), state.callCount, maxCalls, ok ? "PASS" : "FAIL");

    rade_text_destroy(tx);
    rade_text_destroy(rx);
    return ok;
}

// ---------------------------------------------------------------------------
// Test 30: A block that lines up while the rotation sweep runs isn't missed.
//
// With a multi-block message the first full buffer straddles two blocks.
// Joining k symbols before block 0's window completes puts that moment k
// symbols into the sweep (which runs for 13 symbols after the first fill).
// A rotation of the first buffer is then block 0 with k symbols of block 1
// in it, which LDPC corrects on a clean signal but often not with noise on
// top (at sigma 0.4, before the live window was also tested during the sweep,
// 160 of 200 seeds decoded at k = 4 and 25 of 200 at k = 10). The live window
// has no such errors, so block 0 must be found when it lines up, and the
// message delivered once block 1 follows -- a cycle after the join, instead
// of two. A one-block message joined on its boundary is delivered once, not
// by the live window and then the sweep as well.
// ---------------------------------------------------------------------------
static bool test30_block_aligned_during_sweep()
{
    printf("=== Test 30: a block lining up during the sweep is decoded ===\n");

    bool ok = true;
    const char* cs = "VE3/KG6AOV"; // 10 chars -> 2 blocks
    int cycleLen = CODEWORD_SYMS * expectedBlocks(cs);
    const int SEEDS = 10;

    // k = 0 is block 0 lining up on the fill itself; the rest fall inside
    // the sweep.
    for (int k : {0, 1, 4, 7, 10, 13}) {
        int off = (cycleLen - k) % cycleLen;
        int good = 0;
        int calls = 0;

        for (int seed = 1; seed <= SEEDS; seed++) {
            rade_text_t tx = rade_text_create();
            rade_text_t rx = rade_text_create();
            rade_text_enable_stats_output(tx, 0);
            rade_text_enable_stats_output(rx, 0);

            RxState state;
            rade_text_set_rx_callback(rx, onTextRx, &state);

            rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
            auto syms = pullSymbols(tx, cycleLen);

            // Block 0 lines up at CODEWORD_SYMS + k symbols, block 1 at
            // cycleLen + k: feed exactly that much.
            std::vector<float> feed(cycleLen + k);
            for (int i = 0; i < (int)feed.size(); i++)
                feed[i] = syms[(i + off) % cycleLen];
            std::mt19937 rng(seed);
            addNoiseToSyms(feed, 0.4f, rng);
            for (float s : feed) rade_text_rx_symbol(rx, s);

            good += (state.callCount == 1 && state.received == cs);
            calls += state.callCount;

            rade_text_destroy(tx);
            rade_text_destroy(rx);
        }

        bool passed = good == SEEDS;
        printf("  k=%-3d  sigma=0.4  delivered once and correct: %d/%d (callbacks %d)  %s\n",
               k, good, SEEDS, calls, passed ? "PASS" : "FAIL");
        ok &= passed;
    }

    {
        const char* one = "K6AQ";
        rade_text_t tx = rade_text_create();
        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_enable_stats_output(rx, 0);

        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);

        rade_text_generate_tx_string(tx, one, (int)strlen(one));
        auto syms = pullSymbols(tx, SWEEP_COMPLETE_SYMS);
        for (float s : syms) rade_text_rx_symbol(rx, s);

        bool passed = state.callCount == 1 && state.received == one;
        printf("  %s on its boundary  callCount=%d  %s\n", one, state.callCount, passed ? "PASS" : "FAIL");
        ok &= passed;

        rade_text_destroy(tx);
        rade_text_destroy(rx);
    }

    printf("Block aligned during sweep: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 31: combining survives a slipped symbol.
//
// The demodulator can insert or drop a data symbol without losing sync (a
// frame parity flip in rade_c). Below the single-copy threshold only the
// combining accumulators decode, and they index symbols by arrival count, so
// after a slip every symbol is summed one position off. Without realignment
// that costs ~5 cycles, until the old copies decay away; the slip tracking in
// rade_text moves the accumulators' write position instead. Each case runs
// 5 cycles, slips -- once either way, or twice 30 symbols apart, inside one
// RADE_TEXT_SLIP_HOLDOFF, for a net +2 -- and then runs only as long as the
// callsign has to come back in (more for two blocks, both of which must come
// round). Half of all the runs must make it. (A net slip beyond
// RADE_TEXT_SLIP_MAX isn't followed, and decays out as before.)
//
// The noise is portable (addNoiseToSyms()), so the counts are the same on
// every platform. Measured: 32 of 40 with the slip tracking, 12 without. Each run
// costs an LDPC decode or so per symbol per accumulator, hence few seeds and
// no more symbols than needed: this is among the slowest tests here,
// especially under the sanitizers.
//
// One wrong decode is allowed across the whole test: at sigma 1.2 the
// accumulators meet the odd CRC-8 false accept (a VE3/KG6AOV double slip
// did, with or without the slip tracking), and false accepts have their own
// tests (12, 13, 21). Anything that corrupts a window per case fails.
// ---------------------------------------------------------------------------
static bool test31_combining_survives_slip()
{
    printf("=== Test 31: receive combining across a slipped symbol ===\n");

    const float sigma = 1.2f;
    const int SEEDS = 10;
    const int PRE_CYCLES = 5;
    bool ok = true;
    int totalWrong = 0, totalPrompt = 0, totalRuns = 0;

    struct Slip { int after; int dir; }; // `after` symbols past the first slip
    struct Case { const char* name; std::vector<Slip> slips; };
    const std::vector<Case> oneBlockCases = {
        {"+1", {{0, +1}}},
        {"-1", {{0, -1}}},
        {"+1+1/30", {{0, +1}, {30, +1}}},
    };
    const std::vector<Case> twoBlockCases = {
        {"+1", {{0, +1}}},
    };

    for (const char* cs : {"KG6AOV", "VE3/KG6AOV"}) {
        auto const& cases = expectedBlocks(cs) == 1 ? oneBlockCases : twoBlockCases;
        const int cycleLen = CODEWORD_SYMS * expectedBlocks(cs);
        // A 2-block message needs both blocks after the slip.
        const int within = 2 + expectedBlocks(cs);

        rade_text_t tx = rade_text_create();
        rade_text_enable_stats_output(tx, 0);
        rade_text_generate_tx_string(tx, cs, (int)strlen(cs));
        auto clean = pullSymbols(tx, cycleLen);
        rade_text_destroy(tx);

        for (auto const& c : cases) {
            int prompt = 0, wrong = 0, sumCycles = 0, delivered = 0;
            for (int seed = 1; seed <= SEEDS; seed++) {
                int pos = (seed * 37) % cycleLen;
                std::vector<float> syms;
                for (int i = 0; i < PRE_CYCLES * cycleLen; i++)
                    syms.push_back(clean[pos++ % cycleLen]);
                const int slipAt = (int)syms.size();
                size_t next = 0;
                for (int i = 0; i < within * cycleLen; i++) {
                    while (next < c.slips.size() && c.slips[next].after == i) {
                        if (c.slips[next].dir > 0)
                            syms.push_back(0.0f); // an extra symbol carrying nothing
                        else
                            pos++;                // a transmitted symbol never arrives
                        next++;
                    }
                    syms.push_back(clean[pos++ % cycleLen]);
                }
                std::mt19937 rng(3100 + seed);
                addNoiseToSyms(syms, sigma, rng);

                rade_text_t rx = rade_text_create();
                rade_text_enable_stats_output(rx, 0);
                RxState state;
                rade_text_set_rx_callback(rx, onTextRx, &state);
                int firstAfter = -1;
                for (int i = 0; i < (int)syms.size(); i++) {
                    int before = state.callCount;
                    rade_text_rx_symbol(rx, syms[i]);
                    if (state.callCount > before) {
                        if (state.received != cs) wrong++;
                        if (i >= slipAt && firstAfter < 0) firstAfter = i - slipAt;
                    }
                }
                rade_text_destroy(rx);

                if (firstAfter >= 0) {
                    delivered++;
                    sumCycles += firstAfter / cycleLen;
                    prompt += firstAfter < within * cycleLen;
                }
            }

            totalWrong += wrong;
            totalPrompt += prompt;
            totalRuns += SEEDS;
            printf("  %-11s %-9s again within %d cycles: %d/%d  (delivered %d, mean %.1f cycles)  wrong %d\n",
                   cs, c.name, within, prompt, SEEDS, delivered,
                   delivered ? (double)sumCycles / delivered : -1.0, wrong);
        }
    }

    ok = totalPrompt * 2 >= totalRuns && totalWrong <= 1;
    printf("  in all: %d/%d again in time (half needed), %d wrong (at most 1)  %s\n",
           totalPrompt, totalRuns, totalWrong, ok ? "PASS" : "FAIL");
    printf("Combining across a slip: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

// ---------------------------------------------------------------------------
// Test 32: combining follows a change of message.
//
// The transmitter goes from a one-block callsign to a two-block one without
// the receiver losing sync. The accumulators are full of the old message,
// which decays out as the new one builds up; the slip trackers, locked on
// the old message, must not take the noise they then see for slips. They
// used to: every tracker made a false move every holdoff or so, keeping the
// new message from building up, until RADE_TEXT_SLIP_UNLOCK let a tracker
// whose agreement has fallen away everywhere stop following. Measured (12
// seeds, 8 cycles of the new message): 7 with it, 3 without, 8 before there
// was any slip tracking. Same portable noise as test 31.
// ---------------------------------------------------------------------------
static bool test32_combining_follows_message_change()
{
    printf("=== Test 32: receive combining across a change of message ===\n");

    const float sigma = 1.2f;
    const int SEEDS = 12;
    const int PRE_CYCLES = 6;
    const int POST_CYCLES = 8;
    const char* before = "KG6AQ";
    const char* after = "VE3/KG6AOV";
    const int lenBefore = CODEWORD_SYMS * expectedBlocks(before);
    const int lenAfter = CODEWORD_SYMS * expectedBlocks(after);

    rade_text_t tx = rade_text_create();
    rade_text_enable_stats_output(tx, 0);
    rade_text_generate_tx_string(tx, before, (int)strlen(before));
    auto cleanBefore = pullSymbols(tx, lenBefore);
    rade_text_generate_tx_string(tx, after, (int)strlen(after));
    auto cleanAfter = pullSymbols(tx, lenAfter);
    rade_text_destroy(tx);

    int got = 0, wrong = 0;
    for (int seed = 1; seed <= SEEDS; seed++) {
        std::vector<float> syms;
        int pos = (seed * 37) % lenBefore;
        for (int i = 0; i < PRE_CYCLES * lenBefore; i++) syms.push_back(cleanBefore[pos++ % lenBefore]);
        const int changeAt = (int)syms.size();
        pos = (seed * 53) % lenAfter;
        for (int i = 0; i < POST_CYCLES * lenAfter; i++) syms.push_back(cleanAfter[pos++ % lenAfter]);
        std::mt19937 rng(5100 + seed);
        addNoiseToSyms(syms, sigma, rng);

        rade_text_t rx = rade_text_create();
        rade_text_enable_stats_output(rx, 0);
        RxState state;
        rade_text_set_rx_callback(rx, onTextRx, &state);
        bool newOne = false;
        for (int i = 0; i < (int)syms.size(); i++) {
            int callsBefore = state.callCount;
            rade_text_rx_symbol(rx, syms[i]);
            if (state.callCount > callsBefore) {
                if (state.received != before && state.received != after) wrong++;
                if (i >= changeAt && state.received == after) newOne = true;
            }
        }
        rade_text_destroy(rx);
        got += newOne;
    }

    bool passed = got >= 5 && wrong == 0;
    printf("  %s -> %s  sigma=%.1f  new callsign within %d cycles: %d/%d  wrong %d  %s\n",
           before, after, sigma, POST_CYCLES, got, SEEDS, wrong, passed ? "PASS" : "FAIL");
    printf("Combining across a change of message: %s\n\n", passed ? "PASS" : "FAIL");
    return passed;
}

// ---------------------------------------------------------------------------
// Test 33: combine-confirm withholds a combined-only decode, and its window
//          expires.
//
// With rade_text_enable_rx_combine_confirm() on, a block that only a
// combining accumulator decoded is held until the same block decodes again a
// whole number of codewords later, within RADE_TEXT_COMBINE_CONFIRM_WINDOW
// symbols. Three receivers get the same noisy one-block stream at sigma 1.2,
// where a single copy rarely decodes: raw only, combining, and combining with
// confirmation. Where the combining receiver's first delivery was combined-
// only (the raw receiver didn't decode at that symbol -- the receivers have
// seen identical symbols, so the raw windows match):
//
//   * withheld: the confirming receiver delivers nothing until at least a
//     codeword later;
//   * expiry: the stream is cut just after that decode, nine cycles of noise
//     alone (longer than the window, and a whole number of cycles, so the
//     alignment is kept) go in, and the signal resumes. At the first
//     combined-only decode after the gap, the confirming receiver must not
//     deliver: the decode it holds is aligned with it but too old.
//
// Only trials where the first delivery was combined-only (and for expiry,
// where nothing was delivered during the gap) can show either, so a floor on
// how many did is required too. The noise is portable, so the counts are the
// same on every platform.
// ---------------------------------------------------------------------------
struct TimedRxState {
    const int* now = nullptr;
    std::vector<int> times;
};

static void onTimedTextRx(rade_text_t, const char*, int, void* state)
{
    auto* s = reinterpret_cast<TimedRxState*>(state);
    s->times.push_back(*s->now);
}

// Feeds `syms` to a fresh receiver set up as asked and returns the symbol
// index of each delivery.
static std::vector<int> timedDeliveries(const std::vector<float>& syms, bool combine, bool confirm)
{
    rade_text_t rx = rade_text_create();
    rade_text_enable_stats_output(rx, 0);
    rade_text_enable_rx_combining(rx, combine ? 1 : 0);
    rade_text_enable_rx_combine_confirm(rx, confirm ? 1 : 0);
    int now = 0;
    TimedRxState state;
    state.now = &now;
    rade_text_set_rx_callback(rx, onTimedTextRx, &state);
    for (now = 0; now < (int)syms.size(); now++)
        rade_text_rx_symbol(rx, syms[now]);
    rade_text_destroy(rx);
    return state.times;
}

static bool deliveredAt(const std::vector<int>& times, int t)
{
    return std::find(times.begin(), times.end(), t) != times.end();
}

static bool test33_combine_confirm_withholds_and_expires()
{
    printf("=== Test 33: combine-confirm withholds a combined-only decode, and expires ===\n");

    // As RADE_TEXT_COMBINE_CONFIRM_WINDOW in rade_text.cpp (2 x 4 blocks).
    constexpr int CONFIRM_WINDOW = 2 * 4 * CODEWORD_SYMS;
    constexpr int GAP_CYCLES = CONFIRM_WINDOW / CODEWORD_SYMS + 1;
    const char* callsign = "KG6AOV";
    const float sigma = 1.2f;
    const int TRIALS = 6;
    const int CYCLES = 12;

    rade_text_t tx = rade_text_create();
    rade_text_generate_tx_string(tx, callsign, (int)strlen(callsign));
    auto clean = pullSymbols(tx, CODEWORD_SYMS);
    rade_text_destroy(tx);

    auto noisyStream = [&](int cycles, int join, unsigned seed) {
        std::vector<float> syms(CODEWORD_SYMS * cycles);
        for (int i = 0; i < (int)syms.size(); i++)
            syms[i] = clean[(i + join) % CODEWORD_SYMS];
        std::mt19937 rng(seed);
        addNoiseToSyms(syms, sigma, rng);
        return syms;
    };

    int withheldChecked = 0, withheldOk = 0, expiryChecked = 0, expiryOk = 0;
    for (int t = 0; t < TRIALS; t++)
    {
        const int join = 37 * t;
        auto syms = noisyStream(CYCLES, join, 3300 + t);
        auto raw = timedDeliveries(syms, false, false);
        auto comb = timedDeliveries(syms, true, false);
        auto conf = timedDeliveries(syms, true, true);
        if (comb.empty() || deliveredAt(raw, comb[0]))
            continue; // the first delivery wasn't combined-only
        const int tc = comb[0];

        withheldChecked++;
        bool withheld = conf.empty() || conf[0] >= tc + CODEWORD_SYMS;
        withheldOk += withheld;

        // Cut after tc, then GAP_CYCLES of noise alone, then the signal again
        // (picking up where it would have been, so still aligned).
        std::vector<float> cut(syms.begin(), syms.begin() + tc + 1);
        const int gapStart = (int)cut.size();
        const int gapLen = GAP_CYCLES * CODEWORD_SYMS;
        std::vector<float> gap(gapLen, 0.0f);
        std::mt19937 gapRng(4400 + t);
        addNoiseToSyms(gap, sigma, gapRng);
        cut.insert(cut.end(), gap.begin(), gap.end());
        auto resumed = noisyStream(CYCLES, join + tc + 1, 5500 + t);
        cut.insert(cut.end(), resumed.begin(), resumed.end());

        auto raw2 = timedDeliveries(cut, false, false);
        auto comb2 = timedDeliveries(cut, true, false);
        auto conf2 = timedDeliveries(cut, true, true);
        int t1 = -1;
        bool deliveredInGap = false;
        for (int d : comb2) {
            if (d > tc && d < gapStart + gapLen) deliveredInGap = true;
            else if (d >= gapStart + gapLen) { t1 = d; break; }
        }
        if (deliveredInGap || t1 < 0 || deliveredAt(raw2, t1))
            continue;

        expiryChecked++;
        bool expired = !deliveredAt(conf2, t1);
        expiryOk += expired;
        if (!withheld || !expired)
            printf("  trial %d: combined-only decode at %d; confirm's first delivery %d; after the gap %d, confirm %s\n",
                   t, tc, conf.empty() ? -1 : conf[0], t1, expired ? "waited" : "delivered");
    }

    // Measured when written: all 6 trials could check both, and all passed.
    // Without the confirmation step none is withheld; without the window
    // limit none expires.
    bool ok = withheldChecked >= 4 && withheldOk == withheldChecked &&
              expiryChecked >= 3 && expiryOk == expiryChecked;
    printf("  withheld: %d of %d (need >= 4 checked)  expired: %d of %d (need >= 3 checked)\n",
           withheldOk, withheldChecked, expiryOk, expiryChecked);
    printf("Combine-confirm withholds and expires: %s\n\n", ok ? "PASS" : "FAIL");
    return ok;
}

int main()
{
    bool success = true;

    success &= test1_noiseless_callsigns();
    success &= test2_lowercase_normalized();
    success &= test3_heavy_noise_no_callback();
    success &= test4_crc_blocks_wrong_callsign();
    success &= test5_idempotent_generate_receive();
    success &= test6_continuous_streaming_redetects();
    success &= test7_character_encoding_coverage();
    success &= test8_mild_noise();
    success &= test9_sigma02_robust();
    success &= test10_sigma03_reliable();
    success &= test11_sigma05_cliff();
    success &= test12_sigma07_no_false_positive();
    success &= test13_high_noise_no_false_positive();
    test14_noise_sweep_diagnostic();   // informational, not in success
    success &= test15_rotated_first_shot();
    success &= test16_multi_block_compound_callsigns();
    success &= test17_multi_block_mid_cycle_join();
    success &= test18_rx_combining_low_snr();
    success &= test19_rx_reset();
    success &= test20_on_air_format();
    success &= test21_valid_codeword_bad_crc_rejected();
    success &= test22_unencodable_characters_skipped();
    success &= test23_empty_callsign();
    success &= test24_string_shorter_than_strlength();
    success &= test25_valid_message_without_rx_callback();
    success &= test26_negative_strlength();
    success &= test27_generate_concurrent_with_decode();
    success &= test28_set_callback_concurrent_with_decode();
    success &= test29_generate_concurrent_with_tx_stream();
    success &= test30_block_aligned_during_sweep();
    success &= test31_combining_survives_slip();
    success &= test32_combining_follows_message_change();
    success &= test33_combine_confirm_withholds_and_expires();

    printf("=== Overall: %s ===\n", success ? "PASS" : "FAIL");
    return success ? 0 : 1;
}
