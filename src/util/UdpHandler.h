//=========================================================================
// Name:            UdpHandler.h
// Purpose:         Handler for UDP sockets.
//
// Authors:         Mooneer Salem
// License:
//
//  All rights reserved.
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

#ifndef UDP_HANDLER_H
#define UDP_HANDLER_H

#include "ThreadedObject.h"
#include "ThreadedTimer.h"

#include <vector>
#include <future>
#include <atomic>

class UdpHandler : public ThreadedObject
{
public:
    UdpHandler();
    virtual ~UdpHandler();
    
    // Note: host is an IP here, not hostname.
    std::future<void> open() { return open("", 0); }
    std::future<void> open(const char* host, int port, const char* sendIp = nullptr, int sendPort = 0);
    std::future<void> close();
    std::future<void> send(const char* host, int port, const char* buf, int length);
    
protected:
    std::string host_;
    int port_;
    
    virtual void onReceive_(const char* host, int port, char* buf, int length) = 0;
    
private:
    std::thread receiveThread_;
    // Accessed with relaxed ordering: published to receiveImpl_() via the
    // receiveThread_ std::thread creation and torn down after receiveThread_.join()
    // (see disconnect()), so the thread create/join edges carry the ordering; the
    // atomic only guarantees a non-torn read of the fd.
#if defined(WIN32)
    std::atomic<SOCKET> socket_;
#else
    std::atomic<int> socket_;
#endif // defined(WIN32)

    void openImpl_(const char* sendIp, int sendPort);
    void closeImpl_();
    void sendImpl_(const char* host, int port, const char* buf, int length);
    void receiveImpl_();
    
    struct addrinfo* resolveIpAddress_(const char* host, int port);
    bool isMulticastAddress_(struct addrinfo* addr);
    void joinMulticastGroup_(struct addrinfo* addr);
};

#endif // UDP_HANDLER_H
