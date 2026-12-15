//=========================================================================
// Name:            TcpConnectionHandler.h
// Purpose:         Handler for TCP connections.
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

#ifndef TCP_CONNECTION_HANDLER_H
#define TCP_CONNECTION_HANDLER_H

#include "ThreadedObject.h"
#include "ThreadedTimer.h"
#include "GenericFIFO.h"

#include <vector>
#include <future>
#include <atomic>
#include <mutex>

#if defined(ENABLE_TLS_SUPPORT)
#include <openssl/ssl.h>
#include <openssl/err.h> 
#endif // defined(ENABLE_TLS_SUPPORT)

class TcpConnectionHandler : public ThreadedObject
{
public:
    using OnRecvEndFn = std::function<void()>;

    TcpConnectionHandler();
    virtual ~TcpConnectionHandler();
    
    // Ignored (with a warning) if already connected; disconnect() first to
    // connect somewhere else.
    std::future<void> connect(const char* host, int port, bool enableReconnect, bool enableTLS = false);
    std::future<void> disconnect();
    
    std::future<void> send(const char* buf, int length);

    void setOnRecvEndFn(OnRecvEndFn fn);
    
protected:
    std::string host_;
    int port_;
    bool usingTLS_;
    // Reconnect-policy flag. Carries no payload, so relaxed ordering is enough;
    // it just needs to be read/written atomically.
    std::atomic<bool> enableReconnect_;

    // Set once by stopReconnecting_() and never cleared: from then on the
    // reconnect timer queues nothing, whatever enableReconnect_ says (a
    // connect() still in the queue can set that again).
    std::atomic<bool> reconnectStopped_;

    // For destructors, before they wait for the queue: stops the reconnect
    // timer for good, so it can't queue connectImpl_() after that wait, when
    // the object is already being torn down.
    void stopReconnecting_();
    
    virtual void onConnect_() = 0;
    virtual void onDisconnect_() = 0;
    virtual void onReceive_(char* buf, int length) = 0;
    
private:
    friend class TcpConnectionHandlerTest; // grants unit tests access to TLS state

    std::thread receiveThread_;
    ThreadedTimer reconnectTimer_;
    // socket_ / ssl_ / sslCtx_ are accessed with relaxed ordering. They are only
    // ever handed to receiveImpl_() via the receiveThread_ std::thread creation and
    // torn down after receiveThread_.join() (see disconnectImpl_()), so the thread
    // create/join edges provide all the required happens-before; the atomics just
    // guarantee non-torn reads and stop the compiler caching the value across
    // receiveImpl_()'s loop. connectImpl_()/sendImpl_()/disconnectImpl_() all run
    // on the same ThreadedObject worker thread (program order). This stays valid as
    // long as receiveThread_ is re-created per connection rather than long-lived.
#if defined(WIN32)
    std::atomic<SOCKET> socket_;
#else
    std::atomic<int> socket_;
#endif // defined(WIN32)
    // DNS-completion flags, polled in sleep loops. The resolved addrinfo is handed
    // over via std::future (its own synchronisation), so these carry no payload:
    // relaxed ordering.
    std::atomic<bool> ipv4Complete_;
    std::atomic<bool> ipv6Complete_;
    // Cancellation flag polled by connectImpl_(); no payload -> relaxed.
    std::atomic<bool> cancelConnect_;
    // Changes with every connection made and closed, so that an onConnect_()
    // queued for a connection that's closed before it runs can tell and not
    // run. Only used on the worker thread.
    uint64_t connectionGeneration_;
    GenericFIFO<char> receiveBuffer_;
    OnRecvEndFn onRecvEndFn_;
#if defined(ENABLE_TLS_SUPPORT)
    std::atomic<SSL_CTX*> sslCtx_;
    std::atomic<SSL*> ssl_;
    // Serializes SSL_read()/SSL_write() between receiveThread_ and the worker.
    std::mutex sslMutex_;

    int sslWrite_(const char* buf, int length, int& sslErr);
    int sslRead_(char* buf, int length, int& sslErr);
    int sslPending_(); // decrypted bytes SSL_read() can return without the socket
#endif // defined(ENABLE_TLS_SUPPORT)

    void connectImpl_();
    void disconnectImpl_(bool callHandler = true);
    void sendImpl_(const char* buf, int length);
    void receiveImpl_();
    
    // Virtual so unit tests can script DNS answers and timing. The result
    // is released with freeaddrinfo().
    virtual void resolveAddresses_(int addressFamily, const char* host, const char* port, struct addrinfo** result);
#if defined(WIN32)
    void checkConnections_(std::vector<SOCKET>& sockets);
#else
    void checkConnections_(std::vector<int>& sockets);
#endif // defined(WIN32)
};

#endif // TCP_CONNECTION_HANDLER_H
