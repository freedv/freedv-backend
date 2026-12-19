//==========================================================================
// Name:            ldpc_decode.cpp
//
// Purpose:         Tests decode functionality for LDPC codes.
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

#include "ldpc_encode.h"
#include "ldpc_decode.h"
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <array>
#include <functional>
#include <random>
#include <string>
#include <atomic>
#include <thread>

// Map codeword bits to BPSK symbols (bit 0 -> +1, bit 1 -> -1).
static void bits_to_bpsk(const std::array<uint8_t,112>& bits, float syms[112])
{
    for (int k = 0; k < 112; k++) {
        syms[k] = bits[k] ? -1.0f : 1.0f;
    }
}

// Add AWGN; return actual per-symbol noise variance used. Box-Muller on
// mt19937 rather than std::normal_distribution, which each standard library
// implements differently, so the counts checked below are the same on every
// platform.
static float add_noise(float syms[112], float sigma, std::mt19937& rng)
{
    const double twoPi = 6.283185307179586;
    for (int k = 0; k < 112; k += 2) {
        double u1 = ((double)rng() + 1.0) / 4294967297.0; // (0, 1]
        double u2 = (double)rng() / 4294967296.0;         // [0, 1)
        double r = sigma * std::sqrt(-2.0 * std::log(u1));
        syms[k] += (float)(r * std::cos(twoPi * u2));
        syms[k + 1] += (float)(r * std::sin(twoPi * u2));
    }
    return sigma * sigma;
}

int main()
{
    bool success = true;

    // --- Test 1: high SNR decode of the reference codeword ---
    printf("=== Test 1: high-SNR decode ===\n");
    {
        const char* in_str = "01000101011110000010001010001001000000000000000000000000";
        std::array<uint8_t,56> msg{};
        for (int i = 0; i < 56; i++) msg[i] = in_str[i] - '0';

        auto cw = ldpc_encode(msg);
        printf("Codeword: ");
        for (int b : cw) printf("%d", b);
        printf("\n");

        // Map to BPSK
        float syms[112];
        bits_to_bpsk(cw, syms);

        // Add very low noise (sigma=0.05, SNR ~26 dB)
        std::mt19937 rng(42);
        float sigma = 0.05f;
        add_noise(syms, sigma, rng);

        float amplitudes[112];
        for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

        auto res = ldpc_decode(syms, amplitudes, sigma*sigma);
        printf("Converged: %s  iterations: %d\n", res.converged ? "YES" : "NO", res.iterations);
        printf("Decoded:   ");
        for (int b : res.message) printf("%d", b);
        printf("\n");
        printf("Expected:  %s\n", in_str);

        bool match = true;
        for (int i = 0; i < 56; i++) if (res.message[i] != (uint8_t)(in_str[i]-'0')) { match=false; break; }
        printf("Match: %s\n\n", match ? "YES" : "NO");

        success &= match && res.converged;
    }

    // --- Test 2: frame error rate sweep over Eb/N0 ---
    //
    // Swept down into negative Eb/N0 (i.e. lower SNR / higher noise than the
    // code was originally characterized at) to find the actual waterfall
    // floor for BPSK, so it can be compared against the QPSK-era floor.
    printf("=== Test 2: frame error rate vs Eb/N0 ===\n");
    printf("%6s  %6s  %6s  %6s  %6s\n", "Eb/N0", "FER", "iters", "conv", "conv_err");

    std::mt19937 rng(1234);
    const int FRAMES = 500;

    float waterfall_fer10 = NAN;  // lowest Eb/N0 with FER <= 0.10
    float waterfall_fer01 = NAN;  // lowest Eb/N0 with FER <= 0.01

    // The one point that's checked, so a loss of sensitivity fails rather
    // than just printing a worse waterfall. When written, FER was 0.180 at
    // -1 dB, 0.036 at 0 dB and 0.006 at +1 dB (the same on every platform:
    // see add_noise()), so this fails on a loss of about 1 dB; at 500 frames
    // 0.10 is ~7 standard deviations above 0.036.
    constexpr float GATE_EBN0_DB = 0.0f;
    constexpr float GATE_MAX_FER = 0.10f;
    float gate_fer = NAN;

    for (float ebn0_db : {-6.0f, -5.0f, -4.0f, -3.0f, -2.0f, -1.0f,
                           0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f}) {
        // Rate-1/2 BPSK: per-symbol noise variance sigma^2 = 1 / (2 * Eb/N0 * rate)
        float ebn0   = std::pow(10.0f, ebn0_db / 10.0f);
        float sigma2 = 1.0f / (2.0f * ebn0);
        float sigma  = std::sqrt(sigma2);

        int   frame_errors = 0;
        int   frame_errors_conv = 0;
        float total_iters  = 0.0f;

        int conv = 0;
        for (int f = 0; f < FRAMES; f++) {
            std::array<uint8_t,56> msg{};
            for (int j = 0; j < 56; j++) msg[j] = rng() & 1;

            auto cw = ldpc_encode(msg);

            float syms[112];
            bits_to_bpsk(cw, syms);
            add_noise(syms, sigma, rng);

            float amplitudes[112];
            for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

            auto res = ldpc_decode(syms, amplitudes, sigma2);
            conv += res.converged;
            total_iters += res.iterations;
            if (res.message != cw)
            {
                frame_errors++;
                if (res.converged) frame_errors_conv++;
            }
        }

        float fer = (float)frame_errors / FRAMES;
        printf("%6.1f  %6.3f    %4.1f   %5d  %8d\n",
               ebn0_db, fer, total_iters / FRAMES, conv, frame_errors_conv);

        if (ebn0_db == GATE_EBN0_DB) gate_fer = fer;
        if (std::isnan(waterfall_fer10) && fer <= 0.10f) waterfall_fer10 = ebn0_db;
        if (std::isnan(waterfall_fer01) && fer <= 0.01f) waterfall_fer01 = ebn0_db;
    }

    printf("Lowest Eb/N0 with FER<=0.10: %s\n",
           std::isnan(waterfall_fer10) ? "none in range" : (std::to_string(waterfall_fer10) + " dB").c_str());
    printf("Lowest Eb/N0 with FER<=0.01: %s\n",
           std::isnan(waterfall_fer01) ? "none in range" : (std::to_string(waterfall_fer01) + " dB").c_str());
    {
        bool ok = gate_fer <= GATE_MAX_FER;  // false if the point wasn't swept (NaN)
        printf("FER at %.1f dB: %.3f (must be <= %.2f): %s\n\n",
               GATE_EBN0_DB, gate_fer, GATE_MAX_FER, ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 3: LLR sign check for both BPSK constellation points ---
    //
    // Constellation and expected bit (0 or 1):
    //   +1  -> bit=0 -> LLR > 0
    //   -1  -> bit=1 -> LLR < 0
    printf("=== Test 3: LLR sign check ===\n");
    {
        struct { float amp; int bit; } pts[] = {
            { 1,  0},
            {-1,  1},
        };

        bool ok = true;
        float amplitudes[112];
        for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

        for (auto& pt : pts) {
            float syms[112];
            for (int k = 0; k < 112; k++) syms[k] = pt.amp;

            float llr[112];
            ldpc_linear_log_map(syms, amplitudes, 0.01f, llr);

            // Check all 112 symbols: each llr[k] should have the sign predicted
            // by bit. Convention: positive LLR => bit more likely 0.
            for (int k = 0; k < 112; k++) {
                bool llr_ok = (pt.bit == 0) ? (llr[k] > 0.0f) : (llr[k] < 0.0f);
                if (!llr_ok) {
                    printf("  FAIL sym=%g k=%d llr=%g (expected bit=%d)\n",
                           pt.amp, k, llr[k], pt.bit);
                    ok = false;
                }
            }
        }
        printf("LLR sign check: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 4: Noiseless decode – all-zeros and all-ones messages ---
    printf("=== Test 4: noiseless decode (all-zeros and all-ones) ===\n");
    {
        bool ok = true;
        float amplitudes[112];
        for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

        for (int fill : {0, 1}) {
            std::array<uint8_t,56> msg{};
            for (auto& b : msg) b = fill;
            auto cw = ldpc_encode(msg);

            float syms[112];
            bits_to_bpsk(cw, syms);

            auto res = ldpc_decode(syms, amplitudes, 1e-10f);
            bool match = true;
            for (int i = 0; i < 56; i++)
                if (res.message[i] != msg[i]) { match = false; break; }

            printf("all-%ds: converged=%s iterations=%d match=%s\n",
                   fill, res.converged?"YES":"NO", res.iterations, match?"YES":"NO");
            ok &= res.converged && match;
        }
        printf("Noiseless decode: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 5: Single-bit error correction in codeword ---
    //
    // Corrupt exactly one codeword bit by flipping the transmitted BPSK symbol.
    //
    // IMPORTANT: noise_var must be large enough that the per-symbol LLRs stay
    // below ~16 in magnitude.  For |LLR| > 16, single-precision exp(x) has
    // absorbed the constant 1.0 in phi(x) = log((exp(x)+1)/(exp(x)-1)), making
    // phi(x) = 0 and shutting down all BP messages.  This is a known numerical
    // limitation of the current phi implementation.  noise_var=0.5 gives
    // |LLR| ≈ 2 where phi is well-behaved.
    printf("=== Test 5: single codeword bit flip correction (noise_var=0.5) ===\n");
    {
        bool ok = true;
        std::mt19937 rng5(999);

        for (int trial = 0; trial < 30; trial++) {
            std::array<uint8_t,56> msg{};
            for (int j = 0; j < 56; j++) msg[j] = rng5() & 1;
            auto cw = ldpc_encode(msg);

            float syms[112];
            bits_to_bpsk(cw, syms);

            // Flip symbol 0 to the opposite constellation point.
            syms[0] = -syms[0];

            float amplitudes[112];
            for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

            // noise_var=0.5 keeps |LLR|≈1-2, well inside the range where phi is finite
            // and BP messages are nonzero.  At noise_var≪0.01, phi overflows to 0.
            auto res = ldpc_decode(syms, amplitudes, 0.5f);

            bool match = true;
            for (int i = 0; i < 56; i++)
                if (res.message[i] != msg[i]) { match = false; break; }

            if (!res.converged || !match) {
                printf("  FAIL trial=%d converged=%s match=%s (cw[0]=%d)\n",
                       trial, res.converged?"YES":"NO", match?"YES":"NO", cw[0]);
                ok = false;
            }
        }
        printf("Single-bit flip correction: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 5b: a flipped bit is corrected however confident the rest are ---
    //
    // At small noise_var the channel LLRs get large: |LLR| = 2/noise_var for
    // unit symbols, up to the decoder's clamp of 10000. phi(x) = log((e^x+1)/
    // (e^x-1)) used to overflow there (e^x is inf above x ~ 709, giving
    // inf/inf = NaN), so belief propagation ran on NaNs that only an
    // incidental std::max() turned back into the right answer. Each level
    // here must converge to the transmitted message every time, with one
    // symbol flipped.
    printf("=== Test 5b: single flipped bit corrected at high confidence ===\n");
    {
        bool ok = true;
        const float noiseVars[] = {0.01f, 1e-3f, 1e-4f, 1e-6f};  // |LLR| 200 .. 10000 (clamped)
        const int TRIALS = 20;
        for (float nv : noiseVars) {
            std::mt19937 rng5b(999);
            int correct = 0;
            for (int trial = 0; trial < TRIALS; trial++) {
                std::array<uint8_t,56> msg{};
                for (int j = 0; j < 56; j++) msg[j] = rng5b() & 1;
                auto cw = ldpc_encode(msg);

                float syms[112];
                bits_to_bpsk(cw, syms);
                syms[trial % 112] = -syms[trial % 112];  // 1-bit error

                float amplitudes[112];
                for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

                auto res = ldpc_decode(syms, amplitudes, nv);
                bool same = res.converged;
                for (int j = 0; j < 56 && same; j++) same = res.message[j] == msg[j];
                correct += same;
            }
            bool levelOk = correct == TRIALS;
            printf("  noise_var=%g: %d/%d corrected  %s\n", nv, correct, TRIALS, levelOk ? "PASS" : "FAIL");
            ok &= levelOk;
        }
        printf("High-confidence single-bit correction: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 5c: a window with no information doesn't decode ---
    //
    // All-zero amplitudes used to give mean_amp = 0, 0/0 = NaN LLRs, and a
    // "converged" all-zero codeword -- whose all-zero payload passes the
    // text layer's CRC. Likewise a NaN noise variance or NaN symbols.
    printf("=== Test 5c: no-information windows don't converge ===\n");
    {
        bool ok = true;
        float zeros[112] = {};
        float ones[112];
        for (int k = 0; k < 112; k++) ones[k] = 1.0f;
        float nans[112];
        for (int k = 0; k < 112; k++) nans[k] = std::nanf("");

        struct Case { const char* name; const float* syms; const float* amps; float nv; };
        const Case cases[] = {
            {"all-zero symbols and amplitudes", zeros, zeros, 0.5f},
            {"all-zero amplitudes",             ones,  zeros, 0.5f},
            {"all-zero symbols",                zeros, ones,  0.5f},
            {"NaN noise variance",              ones,  ones,  std::nanf("")},
            {"NaN symbols",                     nans,  ones,  0.5f},
        };
        for (const auto& c : cases) {
            auto res = ldpc_decode(c.syms, c.amps, c.nv);
            float llr[112];
            ldpc_linear_log_map(c.syms, c.amps, c.nv, llr);
            bool finite = true;
            for (int k = 0; k < 112; k++) finite &= std::isfinite(llr[k]);
            bool caseOk = !res.converged && finite;
            printf("  %-32s converged=%s  LLRs finite=%s  %s\n", c.name,
                   res.converged ? "YES" : "NO", finite ? "yes" : "no", caseOk ? "PASS" : "FAIL");
            ok &= caseOk;
        }
        printf("No-information windows: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 6: max_iter is respected ---
    printf("=== Test 6: max_iter is respected ===\n");
    {
        bool ok = true;

        // Noiseless: should converge in exactly 1 iteration.
        {
            const char* in_str = "01000101011110000010001010001001000000000000000000000000";
            std::array<uint8_t,56> msg{};
            for (int i = 0; i < 56; i++) msg[i] = in_str[i] - '0';
            auto cw = ldpc_encode(msg);
            float syms[112]; bits_to_bpsk(cw, syms);
            float amplitudes[112];
            for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

            auto res = ldpc_decode(syms, amplitudes, 1e-10f, /*max_iter=*/1);
            printf("max_iter=1 noiseless: converged=%s iterations=%d\n",
                   res.converged?"YES":"NO", res.iterations);
            ok &= (res.iterations == 1);
        }

        // Extreme noise with max_iter=5: iterations should be exactly 5.
        {
            std::array<uint8_t,56> msg{};
            auto cw = ldpc_encode(msg);
            float syms[112]; bits_to_bpsk(cw, syms);
            std::mt19937 rng6(7);
            add_noise(syms, 5.0f, rng6);  // very high noise, unlikely to converge
            float amplitudes[112];
            for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

            auto res = ldpc_decode(syms, amplitudes, 25.0f, /*max_iter=*/5);
            printf("max_iter=5 high-noise: converged=%s iterations=%d\n",
                   res.converged?"YES":"NO", res.iterations);
            // It gives up after exactly max_iter iterations.
            ok &= !res.converged && res.iterations == 5;
        }
        printf("max_iter: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 7: high noise → decoder should not spuriously report convergence ---
    //
    // At very high noise (sigma=8, i.e. BER≈50%) the decoder should almost
    // never report convergence. We run 50 trials and require that at most 5%
    // falsely converge (5% false convergence rate is conservative; the real rate
    // should be essentially zero given how stringent the parity check is).
    printf("=== Test 7: high-noise non-convergence ===\n");
    {
        std::mt19937 rng7(314159);
        int false_conv = 0;
        const int TRIALS = 50;

        for (int t = 0; t < TRIALS; t++) {
            std::array<uint8_t,56> msg{};
            for (int j = 0; j < 56; j++) msg[j] = rng7() & 1;
            auto cw = ldpc_encode(msg);
            float syms[112]; bits_to_bpsk(cw, syms);
            add_noise(syms, 8.0f, rng7);

            float amplitudes[112];
            for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

            auto res = ldpc_decode(syms, amplitudes, 64.0f);
            if (res.converged) false_conv++;
        }

        printf("False convergences: %d / %d\n", false_conv, TRIALS);
        bool ok = (false_conv <= TRIALS / 20);
        printf("High-noise non-convergence: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 8: faded channel with per-symbol amplitudes ---
    //
    // Scale alternating symbols by factors of 0.5 and 2.0 (simulating unequal
    // fading), pass the true per-symbol amplitudes to the decoder, and verify
    // that the decoder still converges and recovers the message.
    printf("=== Test 8: per-symbol fading amplitudes ===\n");
    {
        bool ok = true;
        std::mt19937 rng8(271828);

        for (int trial = 0; trial < 20; trial++) {
            std::array<uint8_t,56> msg{};
            for (int j = 0; j < 56; j++) msg[j] = rng8() & 1;
            auto cw = ldpc_encode(msg);

            float syms[112];
            bits_to_bpsk(cw, syms);

            // Apply per-symbol amplitude scaling.
            float amplitudes[112];
            for (int k = 0; k < 112; k++) {
                float a = (k % 2 == 0) ? 0.5f : 2.0f;
                syms[k] *= a;
                amplitudes[k] = a;
            }

            // Add low background noise.
            float sigma = 0.05f;
            add_noise(syms, sigma, rng8);

            // Normalize to unit amplitude before decoding (as rade_text_rx does).
            for (int k = 0; k < 112; k++) {
                float amp = std::fabs(syms[k]);
                if (amp > 1e-6f) {
                    syms[k] /= amp;
                    amplitudes[k] = amp;
                }
            }

            auto res = ldpc_decode(syms, amplitudes, sigma*sigma);
            bool match = true;
            for (int i = 0; i < 56; i++)
                if (res.message[i] != msg[i]) { match = false; break; }

            if (!res.converged || !match) {
                printf("  FAIL trial=%d converged=%s match=%s\n",
                       trial, res.converged?"YES":"NO", match?"YES":"NO");
                ok = false;
            }
        }
        printf("Per-symbol fading: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 9: message bits are in positions [0..55] of the decoded result ---
    //
    // The LDPC(112,56) codeword is systematic: the first 56 bits must equal the
    // original message bits exactly after a successful decode.
    printf("=== Test 9: systematic codeword – message in first 56 bits ===\n");
    {
        bool ok = true;
        std::mt19937 rng9(161803);

        for (int trial = 0; trial < 30; trial++) {
            std::array<uint8_t,56> msg{};
            for (int j = 0; j < 56; j++) msg[j] = rng9() & 1;
            auto cw = ldpc_encode(msg);

            // Verify the encoder itself is systematic.
            for (int i = 0; i < 56; i++) {
                if (cw[i] != msg[i]) {
                    printf("  FAIL encoder not systematic at bit %d\n", i);
                    ok = false;
                }
            }

            // Noiseless decode.
            float syms[112]; bits_to_bpsk(cw, syms);
            float amplitudes[112];
            for (int k = 0; k < 112; k++) amplitudes[k] = 1.0f;

            auto res = ldpc_decode(syms, amplitudes, 1e-10f);
            for (int i = 0; i < 56; i++) {
                if (res.message[i] != msg[i]) {
                    printf("  FAIL bit mismatch at %d: got %d expected %d\n",
                           i, res.message[i], msg[i]);
                    ok = false;
                }
            }
        }
        printf("Systematic codeword: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    // --- Test 10: two decoders running at the same time ---
    //
    // The belief-propagation message arrays used to be file-scope statics, so
    // two threads decoding concurrently (the RX worker plus anything else that
    // decodes -- a second rade_text_t on the application thread, or a second RX
    // pipeline) overwrote each other's messages. Nothing crashes: both just
    // decode wrong. Under -fsanitize=thread the shared arrays are reported as a
    // data race; here the symptom is asserted directly.
    printf("=== Test 10: concurrent decodes do not share scratch ===\n");
    {
        bool ok = true;
        std::mt19937 rngSetup(20260101);

        std::array<uint8_t,56> msgA{};
        std::array<uint8_t,56> msgB{};
        for (int j = 0; j < 56; j++) { msgA[j] = rngSetup() & 1; msgB[j] = rngSetup() & 1; }
        auto cwA = ldpc_encode(msgA);
        auto cwB = ldpc_encode(msgB);

        // Same faded channel as Test 8: the decoder needs several BP iterations,
        // so the two threads spend most of their time inside ldpc_decode().
        auto decodeOk = [&](const std::array<uint8_t,56>& msg,
                            const std::array<uint8_t,112>& cw) {
            std::mt19937 rng(31415);
            float syms[112];
            bits_to_bpsk(cw, syms);
            float amplitudes[112];
            for (int k = 0; k < 112; k++) {
                float a = (k % 2 == 0) ? 0.5f : 2.0f;
                syms[k] *= a;
            }
            add_noise(syms, 0.05f, rng);
            for (int k = 0; k < 112; k++) {
                float amp = std::fabs(syms[k]);
                if (amp > 1e-6f) {
                    syms[k] /= amp;
                    amplitudes[k] = amp;
                } else {
                    amplitudes[k] = 1.0f;
                }
            }

            auto res = ldpc_decode(syms, amplitudes, 0.05f * 0.05f);
            if (!res.converged) return false;
            for (int i = 0; i < 56; i++)
                if (res.message[i] != msg[i]) return false;
            return true;
        };

        std::atomic<bool> go{false};
        std::atomic<bool> okA{true};
        std::atomic<bool> okB{true};

        auto worker = [&](const std::array<uint8_t,56>& msg,
                         const std::array<uint8_t,112>& cw,
                         std::atomic<bool>& verdict) {
            while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
            for (int i = 0; i < 300; i++)
                if (!decodeOk(msg, cw)) verdict = false;
        };

        std::thread threadA(worker, std::cref(msgA), std::cref(cwA), std::ref(okA));
        std::thread threadB(worker, std::cref(msgB), std::cref(cwB), std::ref(okB));
        go.store(true, std::memory_order_release);
        threadA.join();
        threadB.join();

        if (!okA.load() || !okB.load()) {
            printf("  FAIL threadA=%s threadB=%s\n", okA.load()?"ok":"corrupted", okB.load()?"ok":"corrupted");
        }
        ok = okA.load() && okB.load();
        printf("Concurrent decodes: %s\n\n", ok ? "PASS" : "FAIL");
        success &= ok;
    }

    return success ? 0 : -1;
}
