#ifndef FREEDV_REPORTER_H
#define FREEDV_REPORTER_H

//=========================================================================
// Name:            FreeDVReporter.h
// Purpose:         Implementation of interface to freedv-reporter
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

#include <atomic>
#include <functional>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <string>
#include <thread>
#include <functional>
#include "IReporter.h"

#include "yyjson.h"

// FreeDV Reporter default hostname
#define FREEDV_REPORTER_DEFAULT_HOSTNAME "qso.freedv.org"

// forward declaration
class SocketIoClient;

class FreeDVReporter : public IReporter
{
public:
    using ReporterConnectionFn = std::function<void()>;
    
    // sid, last_update, callsign, grid_square, version, rx_only, connect_time
    // Used for both connect and disconnect
    using ConnectionDataFn = std::function<void(std::string, std::string, std::string, std::string, std::string, bool, std::string)>;
    
    // sid, last_update, callsign, grid_square, frequency
    using FrequencyChangeFn = std::function<void(std::string, std::string, std::string, std::string, uint64_t)>;

    // sid, sideband (UNKNOWN if the station hasn't said). Called after the
    // FrequencyChangeFn for the same freq_change, when the server includes
    // the sideband (servers from before it was reported don't).
    using SidebandChangeFn = std::function<void(std::string, Sideband)>;
    
    // sid, last_update, callsign, grid_square, txMode, transmitting, lastTx
    using TxUpdateFn = std::function<void(std::string, std::string, std::string, std::string, std::string, bool, std::string)>;
    
    // sid, last_update, callsign, grid_square, received_callsign, snr, rxMode
    using RxUpdateFn = std::function<void(std::string, std::string, std::string, std::string, std::string, float, std::string)>;

    // As TxUpdateFn and RxUpdateFn, plus the containing mode: the mode the
    // FreeDV mode is carried in (e.g. "NBeeTV"), or empty if the station
    // didn't report one. Called instead of the TxUpdateFn/RxUpdateFn when set.
    using TxUpdateWithContainingModeFn = std::function<void(std::string, std::string, std::string, std::string, std::string, bool, std::string, std::string)>;
    using RxUpdateWithContainingModeFn = std::function<void(std::string, std::string, std::string, std::string, std::string, float, std::string, std::string)>;
    
    // callsign, frequency, message
    using QsyRequestFn = std::function<void(std::string, uint64_t, std::string)>;

    // callsign, frequency, message, sideband (the requester's; UNKNOWN if
    // they or the server didn't say)
    using QsyRequestWithSidebandFn = std::function<void(std::string, uint64_t, std::string, Sideband)>;
    
    // sid, last_update, message
    using MessageUpdateFn = std::function<void(std::string, std::string, std::string)>;

    // Connection successful -- no arguments
    using ConnectionSuccessfulFn = std::function<void()>;
    
    // About to show self -- no arguments
    using AboutToShowSelfFn = std::function<void()>;
    
    // Finished receiving multiple messages
    using RecvEndFn = std::function<void()>;

    // The server refused to let us report (e.g. it didn't accept the
    // callsign). The argument is the server's reason, possibly empty. From
    // then on this object reconnects to view the other stations only.
    using ReportingRefusedFn = std::function<void(std::string)>;

    FreeDVReporter(std::string hostname, std::string callsign, std::string gridSquare, std::string software, bool rxOnly, bool writeOnly = false, bool useSecureConnection = false);
    virtual ~FreeDVReporter();

    void connect();

    // Asks a station to come to the given frequency, on the sideband we've
    // reported (see sidebandChange()).
    void requestQSY(std::string const& sid, uint64_t frequencyHz, std::string const& message);
    void updateMessage(std::string const& message);
    
    virtual void freqChange(uint64_t frequency) override;
    virtual void sidebandChange(Sideband sideband) override;
    virtual void transmit(std::string mode, bool tx) override;

    // As transmit(), also reporting the mode the FreeDV mode is carried in
    // (e.g. "NBeeTV"). Empty for none, which is what transmit() reports.
    void transmit(std::string const& mode, bool tx, std::string const& containingMode);
    
    virtual void inAnalogMode(bool inAnalog) override;
    
    virtual void addReceiveRecord(std::string callsign, std::string mode, uint64_t frequency, signed char snr) override;

    // As addReceiveRecord(), also reporting the mode the received FreeDV
    // mode was carried in (e.g. "NBeeTV"). Empty for none.
    void addReceiveRecord(std::string const& callsign, std::string const& mode, uint64_t frequency, signed char snr, std::string const& containingMode);
    virtual void send() override;
    
    void setOnReporterConnectFn(ReporterConnectionFn fn);
    void setOnReporterDisconnectFn(ReporterConnectionFn fn);
    
    void setOnUserConnectFn(ConnectionDataFn fn);
    void setOnUserDisconnectFn(ConnectionDataFn fn);
    void setOnFrequencyChangeFn(FrequencyChangeFn fn);
    void setOnSidebandChangeFn(SidebandChangeFn fn);
    void setOnTransmitUpdateFn(TxUpdateFn fn);
    void setOnReceiveUpdateFn(RxUpdateFn fn);
    void setOnTransmitUpdateWithContainingModeFn(TxUpdateWithContainingModeFn fn);
    void setOnReceiveUpdateWithContainingModeFn(RxUpdateWithContainingModeFn fn);
    
    void setOnQSYRequestFn(QsyRequestFn fn);

    // As setOnQSYRequestFn(), with the sideband to go to as well. Called
    // instead of the QsyRequestFn when set.
    void setOnQSYRequestWithSidebandFn(QsyRequestWithSidebandFn fn);
    void setMessageUpdateFn(MessageUpdateFn fn);
    void setConnectionSuccessfulFn(ConnectionSuccessfulFn fn);
    void setAboutToShowSelfFn(AboutToShowSelfFn fn);

    void setRecvEndFn(RecvEndFn fn);
    void setReportingRefusedFn(ReportingRefusedFn fn);
    
    void hideFromView();
    void showOurselves();

    // Whether we have what reporting needs and the server hasn't refused it.
    bool isValidForReporting();
    
private:
    friend class FreeDVReporterTest; // grants unit tests access to event handlers/state
    enum {
        FREEDV_REPORTER_PROTOCOL_VERSION = 2
    };
    
    std::mutex objMutex_;
    // Always read/written while holding objMutex_, which supplies the ordering;
    // the atomic itself only needs relaxed. (Kept atomic rather than a plain bool
    // to keep tooling like TSan happy about the lock-free-looking accessors.)
    std::atomic<bool> isFullyConnected_;

    // Set once the server refuses a reporting connection: we then connect
    // to view only, and report nothing.
    std::atomic<bool> reportingRefused_;
    
    SocketIoClient* sioClient_;
    std::string hostname_;
    std::string callsign_;
    std::string gridSquare_;
    std::string software_;
    uint64_t lastFrequency_;
    Sideband sideband_;
    std::string mode_;
    std::string containingMode_;
    bool tx_;
    bool rxOnly_;
    bool hidden_;
    std::string message_;
    bool writeOnly_;
    bool useSecureConnection_;
    
    ReporterConnectionFn onReporterConnectFn_;
    ReporterConnectionFn onReporterDisconnectFn_;
    
    ConnectionDataFn onUserConnectFn_;
    ConnectionDataFn onUserDisconnectFn_;
    FrequencyChangeFn onFrequencyChangeFn_;
    SidebandChangeFn onSidebandChangeFn_;
    TxUpdateFn onTransmitUpdateFn_;
    RxUpdateFn onReceiveUpdateFn_;
    TxUpdateWithContainingModeFn onTransmitUpdateWithContainingModeFn_;
    RxUpdateWithContainingModeFn onReceiveUpdateWithContainingModeFn_;
    
    QsyRequestFn onQsyRequestFn_;
    QsyRequestWithSidebandFn onQsyRequestWithSidebandFn_;
    MessageUpdateFn onMessageUpdateFn_;
    ConnectionSuccessfulFn onConnectionSuccessfulFn_;
    AboutToShowSelfFn onAboutToShowSelfFn_;
    
    RecvEndFn onRecvEndFn_;
    ReportingRefusedFn onReportingRefusedFn_;
        
    void connect_();

    // A sideband as the server sends it ("USB", "LSB" or ""; see
    // IReporter::SidebandName()).
    static Sideband sidebandFromJson_(yyjson_val* sideband);

    // The socket.io auth object for the role we connect as (frees nothing).
    yyjson_mut_doc* createAuthDoc_();
    void onConnectError_(std::string const& message);
    
    void freqChangeImpl_(uint64_t frequency);
    void transmitImpl_(std::string const& mode, bool tx, std::string const& containingMode);
    void sendMessageImpl_(std::string const& message);
    
    void hideFromViewImpl_();
    void showOurselvesImpl_();
    
    void onFreeDVReporterNewConnection_(yyjson_val* msgParams);
    void onFreeDVReporterConnectionSuccessful_(yyjson_val* msgParams);
    void onFreeDVReporterRemoveConnection_(yyjson_val* msgParams);
    void onFreeDVReporterTransmitReport_(yyjson_val* msgParams);
    void onFreeDVReporterReceiveReport_(yyjson_val* msgParams);
    void onFreeDVReporterFrequencyChange_(yyjson_val* msgParams);
    void onFreeDVReporterMessageUpdate_(yyjson_val* msgParams);
    void onFreeDVReporterQsyRequest_(yyjson_val* msgParams);
    void onFreeDVReporterBulkUpdate_(yyjson_val* msgParams);
};

#endif // FREEDV_REPORTER_H
