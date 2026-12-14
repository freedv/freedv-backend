// Built against an installed backend (see the "package" CI job): uses each
// of its libraries through its installed headers, CMake package or
// pkg-config file.
#include <cstdio>
#include <memory>

#include "os/os_interface.h"
#include "logging/ulog.h"
#include "Semaphore.h"
#include "SocketIoClient.h"
#include "ResampleStep.h"
#include "RNNoiseStep.h"
#include "RADETransmitStep.h"
#include "MinimalTxRxThread.h"
#include "FreeDVReporter.h"
#include "CsvReporter.h"

int main()
{
    ResampleStep resample(48000, 8000);
    short in[480] = {0};
    int numOut = 0;
    resample.execute(in, 480, &numOut);

    rade_speech_enc* enc = rade_speech_enc_open();
    rade_speech_enc_close(enc);

    std::unique_ptr<FreeDVReporter> reporter(
        new FreeDVReporter("localhost", "N0CALL", "AA00", "test", true));
    reporter.reset();

    log_info("consumer: %d samples out", numOut);
    std::printf("ok %d\n", numOut);
    return numOut > 0 ? 0 : 1;
}
