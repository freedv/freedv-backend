// Tests that reset() on the RADE transmit and receive steps discards the
// state those steps own: buffered input samples, partially collected
// features and queued EOO (end-of-over) samples.
//
// The RADE state and the speech encoder and decoder (LPCNet, FARGAN) are
// owned by the caller and passed in, so reset() can't (and shouldn't) reset
// them. The tests are built
// so those objects are untouched where outputs are compared bit-exactly:
// samples that stay buffered inside the step (fewer than one frame) never
// reach RADE/LPCNet, so after reset() the step must behave exactly like a
// fresh one on equally fresh RADE state.

#include <cmath>
#include <cstring>
#include <memory>
#include <vector>
#include <string>

#include "RADETransmitStep.h"
#include "RADEReceiveStep.h"
#include "PipelineTestCommon.h"
#include "rade_text.h"

#ifndef M_PI // not defined by every C library (e.g. on Windows)
#define M_PI 3.14159265358979323846
#endif

// Unit-test hooks read by the RADE steps (empty disables feature dumps).
#include "pipeline_globals.h"

namespace {

// One independent set of RADE/LPCNet/FARGAN state, as MinimalTxRxThread sets
// up per mode.
struct RadeSession
{
    struct rade* dv = nullptr;
    rade_speech_enc* speechEnc = nullptr;
    rade_speech_dec* speechDec = nullptr;

    RadeSession()
    {
        char modelFile[1] = {0};
        dv = rade_open(modelFile, RADE_USE_C_ENCODER | RADE_USE_C_DECODER | RADE_MODE_V2);
        assert(dv != nullptr);
        speechEnc = rade_speech_enc_open();
        assert(speechEnc != nullptr);
        speechDec = rade_speech_dec_open();
        assert(speechDec != nullptr);
    }

    ~RadeSession()
    {
        rade_speech_dec_close(speechDec);
        rade_speech_enc_close(speechEnc);
        rade_close(dv);
    }

    RADETransmitStep* makeTx() { return new RADETransmitStep(dv, speechEnc); }

    RADEReceiveStep* makeRx()
    {
        return new RADEReceiveStep(
            dv, speechDec, nullptr,
            +[](RADEReceiveStep*) FREEDV_NONBLOCKING {},
            +[]() FREEDV_NONBLOCKING { return 0.0f; });
    }
};

// Speech-band test signal: a few harmonics with slow amplitude modulation
// plus a little noise, so the encoder has something voice-like to work on.
std::vector<short> makeSpeechLike(int sampleRate, float seconds)
{
    std::vector<short> result((size_t)(sampleRate * seconds));
    unsigned state = 12345;
    for (size_t n = 0; n < result.size(); n++)
    {
        float t = (float)n / sampleRate;
        float envelope = 0.5f + 0.5f * sinf(2.0f * (float)M_PI * 3.0f * t);
        float v = 0;
        for (int h = 1; h <= 5; h++)
        {
            v += sinf(2.0f * (float)M_PI * 150.0f * h * t) / h;
        }
        state = state * 1664525u + 1013904223u;
        float noise = ((float)(state >> 16) / 65535.0f - 0.5f) * 0.05f;
        result[n] = (short)(6000.0f * envelope * v + 6000.0f * noise);
    }
    return result;
}

// Feeds the signal through the step in 10 ms chunks. Returns everything the
// step produced; per-chunk output counts go to `counts` if given.
std::vector<short> run(IPipelineStep& step, const std::vector<short>& input, std::vector<int>* counts = nullptr)
{
    std::vector<short> output;
    int chunk = step.getInputSampleRate() / 100;
    std::vector<short> buf(chunk);
    for (size_t offset = 0; offset + chunk <= input.size(); offset += chunk)
    {
        std::copy(input.begin() + offset, input.begin() + offset + chunk, buf.begin());
        int numOut = 0;
        short* out = step.execute(buf.data(), chunk, &numOut);
        output.insert(output.end(), out, out + numOut);
        if (counts) counts->push_back(numOut);
    }
    return output;
}

bool sameSamples(const std::vector<short>& actual, const std::vector<short>& expected)
{
    if (actual.size() != expected.size())
    {
        std::cerr << "[" << actual.size() << " samples vs " << expected.size() << " from a fresh step]...";
        return false;
    }
    for (size_t i = 0; i < actual.size(); i++)
    {
        if (actual[i] != expected[i])
        {
            std::cerr << "[first difference at sample " << i << " of " << actual.size() << "]...";
            return false;
        }
    }
    return true;
}

const std::vector<short>& speech()
{
    static std::vector<short> signal = makeSpeechLike(RADE_SPEECH_SAMPLE_RATE, 3.0f);
    return signal;
}

bool txResetDiscardsBufferedSamples()
{
    std::vector<short> expected;
    {
        RadeSession session;
        std::unique_ptr<RADETransmitStep> fresh(session.makeTx());
        expected = run(*fresh, speech());
    }

    RadeSession session;
    std::unique_ptr<RADETransmitStep> step(session.makeTx());

    // Less than one LPCNet frame: stays in the step's input FIFO and never
    // reaches the encoder.
    std::vector<short> partial(RADE_SPEECH_FRAME_SAMPLES / 2, 20000);
    int numOut = -1;
    step->execute(partial.data(), partial.size(), &numOut);
    bool result = numOut == 0;

    step->reset();
    result &= !expected.empty();
    result &= sameSamples(run(*step, speech()), expected);
    return result;
}

bool txResetDiscardsPartialFeatures()
{
    std::vector<int> expectedCounts;
    {
        RadeSession session;
        std::unique_ptr<RADETransmitStep> fresh(session.makeTx());
        run(*fresh, speech(), &expectedCounts);
    }

    RadeSession session;
    std::unique_ptr<RADETransmitStep> step(session.makeTx());

    // A few whole frames: features are collected but not yet enough for a
    // RADE modem frame, so nothing is output.
    std::vector<short> frames(RADE_SPEECH_FRAME_SAMPLES * 3, 1000);
    int numOut = -1;
    step->execute(frames.data(), frames.size(), &numOut);
    bool result = numOut == 0;

    // After reset() the partial feature set must be gone: modem frames come
    // out after exactly as much input as for a fresh step. (Sample values
    // differ because the shared LPCNet encoder state has advanced.)
    step->reset();
    std::vector<int> counts;
    run(*step, speech(), &counts);
    result &= counts == expectedCounts;
    if (counts != expectedCounts)
    {
        size_t i = 0;
        while (i < counts.size() && i < expectedCounts.size() && counts[i] == expectedCounts[i]) i++;
        std::cerr << "[output timing differs from a fresh step at chunk " << i << "]...";
    }
    return result;
}

bool txResetDiscardsQueuedEoo()
{
    RadeSession session;
    std::unique_ptr<RADETransmitStep> step(session.makeTx());

    // restartVocoder() queues the EOO burst; a zero-length execute() drains it.
    step->restartVocoder();
    int numOut = -1;
    step->execute(nullptr, 0, &numOut);
    bool result = numOut == step->eooLengthInSamples() && numOut > 0;

    // Queued but reset before being drained: must be discarded.
    step->restartVocoder();
    step->reset();
    step->execute(nullptr, 0, &numOut);
    result &= numOut == 0;
    return result;
}

bool rxResetDiscardsBufferedSamples()
{
    // Modem signal from a separate transmitter session.
    std::vector<short> modem;
    {
        RadeSession session;
        std::unique_ptr<RADETransmitStep> tx(session.makeTx());
        modem = run(*tx, makeSpeechLike(RADE_SPEECH_SAMPLE_RATE, 6.0f));
    }

    std::vector<short> expected;
    int expectedSync = 0;
    {
        RadeSession session;
        std::unique_ptr<RADEReceiveStep> fresh(session.makeRx());
        expected = run(*fresh, modem);
        expectedSync = fresh->getSync();
    }

    RadeSession session;
    std::unique_ptr<RADEReceiveStep> step(session.makeRx());

    // Fewer samples than RADE needs for a frame: stays in the step's input
    // FIFO, so the shared RADE state is untouched.
    std::vector<short> junk(100, 15000);
    int numOut = -1;
    step->execute(junk.data(), junk.size(), &numOut);
    bool result = numOut == 0;

    step->reset();
    auto actual = run(*step, modem);

    // The fresh receiver must actually have decoded speech, or the
    // comparison below proves nothing.
    result &= expectedSync != 0 && !expected.empty();
    result &= sameSamples(actual, expected);
    result &= step->getSync() == expectedSync;
    return result;
}

bool rxStateAccessors()
{
    RadeSession session;
    std::unique_ptr<RADEReceiveStep> step(session.makeRx());

    static std::atomic<int> rxState(0);
    step->setRxStateFn(+[]() FREEDV_NONBLOCKING { return &rxState; });
    bool result = step->getRxStateFn()() == &rxState;

    int obj = 0;
    step->setStateObj(&obj);
    result &= step->getStateObj() == &obj;
    result &= step->getInputSampleRate() == RADE_MODEM_SAMPLE_RATE;
    result &= step->getOutputSampleRate() == RADE_SPEECH_SAMPLE_RATE;
    return result;
}

bool txLargeFeedStopsAtOutputLimit()
{
    RadeSession session;
    std::unique_ptr<RADETransmitStep> step(session.makeTx());

    // All 3 s fed in one call: the loop must stop on the output-capacity
    // check (room for one more modem frame), not on the input running out.
    auto input = makeSpeechLike(RADE_SPEECH_SAMPLE_RATE, 3.0f);
    int perFrame = rade_n_tx_out(session.dv);
    int numOut = -1;
    short* out = step->execute(input.data(), (int)input.size(), &numOut);
    int wholeFrames = (RADE_MODEM_SAMPLE_RATE - 1) / perFrame;
    bool result = out != nullptr && numOut > 0 && numOut == wholeFrames * perFrame;
    if (!result)
    {
        std::cerr << "[" << numOut << " output samples, expected " << wholeFrames * perFrame
                  << " (" << wholeFrames << " x " << perFrame << ")]...";
    }
    return result;
}

bool txRestartQueueOverflowDropsEoo()
{
    RadeSession session;
    std::unique_ptr<RADETransmitStep> step(session.makeTx());
    int eoo = step->eooLengthInSamples();

    // The output FIFO (RADE_MODEM_SAMPLE_RATE slots, one always kept free)
    // fits exactly `fits` bursts; the next restartVocoder() can't queue its
    // EOO and must drop it instead.
    int fits = (RADE_MODEM_SAMPLE_RATE - 1) / eoo;
    for (int i = 0; i <= fits; i++) step->restartVocoder();

    int numOut = -1;
    step->execute(nullptr, 0, &numOut);
    bool result = eoo > 0 && fits >= 1 && numOut == fits * eoo && numOut < (fits + 1) * eoo;
    if (!result)
    {
        std::cerr << "[" << numOut << " samples queued, expected " << fits * eoo << " of "
                  << (fits + 1) << " restarts of " << eoo << "]...";
    }
    return result;
}

bool rxAppliesFrequencyOffset()
{
    std::vector<short> modem;
    {
        RadeSession session;
        std::unique_ptr<RADETransmitStep> tx(session.makeTx());
        modem = run(*tx, makeSpeechLike(RADE_SPEECH_SAMPLE_RATE, 2.0f));
    }

    // A receiver configured with a non-zero frequency offset must shift the
    // incoming stream instead of passing it through unmodified. (An offset
    // within the ±31 Hz V2 acquires over: from rade_c PR #31, a signal
    // further off than that is rejected as a false sync, and gives nothing.)
    // RADE corrects such an offset itself, so the output isn't expected to
    // be worse, just different: two receivers without an offset give the
    // same samples, and the one with it must not.
    auto receive = [&](float offsetHz) {
        RadeSession session;
        static float offset;
        offset = offsetHz;
        std::unique_ptr<RADEReceiveStep> step(new RADEReceiveStep(
            session.dv, session.speechDec, nullptr,
            +[](RADEReceiveStep*) FREEDV_NONBLOCKING {},
            +[]() FREEDV_NONBLOCKING { return offset; }));
        return run(*step, modem);
    };
    auto unshifted = receive(0.0f);
    auto unshiftedAgain = receive(0.0f);
    auto shifted = receive(20.0f);

    bool result = !shifted.empty();
    if (!result)
    {
        std::cerr << "[no output samples from shifted receiver]...";
    }
    if (!sameSamples(unshiftedAgain, unshifted))
    {
        std::cerr << "[the receiver isn't repeatable, so the offset can't be told apart]...";
        result = false;
    }
    if (shifted == unshifted)
    {
        std::cerr << "[the offset changed nothing]...";
        result = false;
    }
    return result;
}

bool rxTextWithoutCallsignTextState()
{
    // V2 streams the callsign one data symbol per modem frame (~25 bits/s)
    // rather than in the end-of-over. Ten seconds carries the one-block
    // message about twice, with time for the receiver to acquire first. (No
    // noise, so it's repeatable: measured, the first decode needs 6 s of
    // speech and 10 s gives two, so the margin is most of a cycle.)
    RadeSession session;
    rade_text_t txText = rade_text_create();
    rade_text_generate_tx_string(txText, "K6AQ", 4);

    std::vector<short> modem;
    {
        std::unique_ptr<RADETransmitStep> tx(new RADETransmitStep(session.dv, session.speechEnc, txText));
        modem = run(*tx, makeSpeechLike(RADE_SPEECH_SAMPLE_RATE, 10.0f));
        tx->restartVocoder();
        int drained = -1;
        while (drained != 0)
        {
            short* out = tx->execute(nullptr, 0, &drained);
            if (drained > 0) modem.insert(modem.end(), out, out + drained);
        }
    }
    rade_text_destroy(txText);
    modem.insert(modem.end(), RADE_MODEM_SAMPLE_RATE, 0); // settle the decoder

    // A receiver with callsign text state proves the text really is on the wire.
    int callsigns = 0;
    rade_text_t rxText = rade_text_create();
    rade_text_set_rx_callback(rxText, +[](rade_text_t, const char* txt, int length, void* state) {
        if (length == 4 && strncmp(txt, "K6AQ", 4) == 0) (*reinterpret_cast<int*>(state))++;
    }, &callsigns);
    {
        RadeSession textSession;
        std::unique_ptr<RADEReceiveStep> textRx(new RADEReceiveStep(
            textSession.dv, textSession.speechDec, rxText,
            +[](RADEReceiveStep*) FREEDV_NONBLOCKING {},
            +[]() FREEDV_NONBLOCKING { return 0.0f; }));
        run(*textRx, modem);
    }
    rade_text_destroy(rxText);

    // The same stream through a receiver with no text state: the data
    // symbols must be ignored and the speech decoded as usual.
    RadeSession rxSession;
    std::unique_ptr<RADEReceiveStep> plainRx(rxSession.makeRx());
    auto out = run(*plainRx, modem);

    bool result = callsigns >= 1 && !out.empty();
    if (!result)
    {
        std::cerr << "[" << callsigns << " callsigns on the text receiver, " << out.size()
                  << " output samples on the plain one]...";
    }
    return result;
}

// reset() discards the text decoder's position in the transmitter's cycle,
// which is what a half-duplex hiatus leaves stale: the combining
// accumulators index symbols by arrival count, so without it the symbols
// either side of the gap would be summed as if they carried the same bits.
//
// Checked directly: one symbol short of a whole codeword is fed to the text
// decoder, the step is reset, and the last symbol must then decode nothing --
// it would complete the codeword (and deliver the callsign, as the control
// without the reset shows) if reset() had left the decoder alone.
bool rxResetDiscardsTextPosition()
{
    constexpr int CODEWORD_SYMS = 112;
    rade_text_t txText = rade_text_create();
    rade_text_generate_tx_string(txText, "K6AQ", 4);
    std::vector<float> syms(CODEWORD_SYMS);
    for (float& sym : syms) sym = rade_text_tx_next_symbol(txText);
    rade_text_destroy(txText);

    auto deliveries = [&](bool resetStep) {
        int got = 0;
        rade_text_t rxText = rade_text_create();
        rade_text_set_rx_callback(rxText, +[](rade_text_t, const char*, int, void* state) {
            (*reinterpret_cast<int*>(state))++;
        }, &got);
        RadeSession rxSession;
        std::unique_ptr<RADEReceiveStep> rx(new RADEReceiveStep(
            rxSession.dv, rxSession.speechDec, rxText,
            +[](RADEReceiveStep*) FREEDV_NONBLOCKING {},
            +[]() FREEDV_NONBLOCKING { return 0.0f; }));
        for (int i = 0; i < CODEWORD_SYMS - 1; i++) rade_text_rx_symbol(rxText, syms[i]);
        if (resetStep) rx->reset();
        rade_text_rx_symbol(rxText, syms[CODEWORD_SYMS - 1]);
        rx.reset();
        rade_text_destroy(rxText);
        return got;
    };

    int withoutReset = deliveries(false);
    int withReset = deliveries(true);
    bool result = withoutReset == 1 && withReset == 0;
    if (!result)
    {
        std::cerr << "[" << withoutReset << " deliveries without reset (want 1), " << withReset
                  << " after reset (want 0)]...";
    }
    return result;
}

// Text deliveries recorded by a rade_text RX callback. The callback runs on
// the real-time RX path (under rtsan in sanitizer builds), so it records into
// fixed storage rather than allocating.
struct Deliveries
{
    static constexpr int MAX_DELIVERIES = 64;
    static constexpr int MAX_TEXT = 64;
    char text[MAX_DELIVERIES][MAX_TEXT];
    int count = 0;     // deliveries stored in text[]
    int overflow = 0;  // deliveries that didn't fit
};

// And through the modem: reset() half-way through a stream must leave the
// text decoder working, the callsign arriving again out of the second half
// alone, and nothing that isn't the callsign arriving at all.
bool rxResetMidStreamKeepsTextDecoding()
{
    RadeSession session;
    rade_text_t txText = rade_text_create();
    rade_text_generate_tx_string(txText, "K6AQ", 4);

    std::vector<short> modem;
    {
        std::unique_ptr<RADETransmitStep> tx(new RADETransmitStep(session.dv, session.speechEnc, txText));
        modem = run(*tx, makeSpeechLike(RADE_SPEECH_SAMPLE_RATE, 20.0f));
        tx->restartVocoder();
        int drained = -1;
        while (drained != 0)
        {
            short* out = tx->execute(nullptr, 0, &drained);
            if (drained > 0) modem.insert(modem.end(), out, out + drained);
        }
    }
    rade_text_destroy(txText);

    Deliveries deliveries;
    rade_text_t rxText = rade_text_create();
    rade_text_set_rx_callback(rxText, +[](rade_text_t, const char* txt, int length, void* state) {
        Deliveries* d = reinterpret_cast<Deliveries*>(state);
        if (d->count >= Deliveries::MAX_DELIVERIES || length >= Deliveries::MAX_TEXT)
        {
            d->overflow++;
            return;
        }
        memcpy(d->text[d->count], txt, length);
        d->text[d->count][length] = '\0';
        d->count++;
    }, &deliveries);

    RadeSession rxSession;
    std::unique_ptr<RADEReceiveStep> rx(new RADEReceiveStep(
        rxSession.dv, rxSession.speechDec, rxText,
        +[](RADEReceiveStep*) FREEDV_NONBLOCKING {},
        +[]() FREEDV_NONBLOCKING { return 0.0f; }));

    // A hiatus half-way through, as going half-duplex is: the first half is
    // decoded, then the step is reset before the second half arrives.
    const size_t half = modem.size() / 2;
    run(*rx, std::vector<short>(modem.begin(), modem.begin() + half));
    const int beforeReset = deliveries.count;
    rx->reset();
    run(*rx, std::vector<short>(modem.begin() + half, modem.end()));
    rx.reset();
    rade_text_destroy(rxText);

    // A delivery that didn't fit can't be checked, so it fails the test.
    bool result = beforeReset > 0 && deliveries.count > beforeReset && deliveries.overflow == 0;
    for (int i = 0; i < deliveries.count; i++)
    {
        result &= (strcmp(deliveries.text[i], "K6AQ") == 0);
    }

    if (!result)
    {
        std::cerr << "[" << beforeReset << " deliveries before the reset, " << (deliveries.count - beforeReset)
                  << " after, " << deliveries.overflow << " that didn't fit]...";
    }
    return result;
}

// Regression: feeding far more modem audio than the RX step's output buffer
// can hold in a single execute() call must stop at the buffer's capacity.
// One rade_rx call supplies up to rade_n_features_in_out(dv_) features and,
// together with whatever pendingFeatures_ already holds, can complete several
// LPCNET frames at once; the loop guard used to reserve room for only one
// frame per call, so the last accepted iteration could memcpy past the end
// of outputSamples_.
bool rxSingleExecuteClampsAtOutputCapacity()
{
    RadeSession session;
    std::unique_ptr<RADETransmitStep> tx(session.makeTx());
    std::unique_ptr<RADEReceiveStep> rx(session.makeRx());

    std::vector<short> modem = run(*tx, makeSpeechLike(RADE_SPEECH_SAMPLE_RATE, 10.0f));
    bool result = modem.size() > static_cast<size_t>(rx->getOutputSampleRate());

    int numOut = 0;
    short* out = rx->execute(modem.data(), static_cast<int>(modem.size()), &numOut);
    result &= out != nullptr;
    result &= numOut > 0;
    result &= numOut <= rx->getOutputSampleRate();

    if (!result)
    {
        std::cerr << "[" << numOut << " samples from a single-execute rx run, "
                  << "outside the 0.." << rx->getOutputSampleRate() << " range]...";
    }
    return result;
}

} // namespace

int main()
{
    rade_initialize();

    TEST_CASE(txResetDiscardsBufferedSamples);
    TEST_CASE(txResetDiscardsPartialFeatures);
    TEST_CASE(txResetDiscardsQueuedEoo);
    TEST_CASE(rxResetDiscardsBufferedSamples);
    TEST_CASE(rxStateAccessors);
    TEST_CASE(txLargeFeedStopsAtOutputLimit);
    TEST_CASE(txRestartQueueOverflowDropsEoo);
    TEST_CASE(rxAppliesFrequencyOffset);
    TEST_CASE(rxTextWithoutCallsignTextState);
    TEST_CASE(rxResetDiscardsTextPosition);
    TEST_CASE(rxResetMidStreamKeepsTextDecoding);
    TEST_CASE(rxSingleExecuteClampsAtOutputCapacity);

    rade_finalize();
    return 0;
}
