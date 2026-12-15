//=========================================================================
// Name:            SocketIoClient.cpp
// Purpose:         Handler for socket.io connections.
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

#include <climits>
#include <iostream>
#include <memory>
#include <sstream>

#include "SocketIoClient.h"
#include "logging/ulog.h"

using websocketpp::lib::placeholders::_1;
using websocketpp::lib::placeholders::_2;
using websocketpp::lib::bind;

#define SOCKET_IO_TX_PREFIX "42"
#define DEFAULT_PING_TIMER_INTERVAL_MS (30000)

SocketIoClient::SocketIoClient()
    : pingTimer_(DEFAULT_PING_TIMER_INTERVAL_MS, [&](ThreadedTimer&) {
        log_warn("did not receive ping from server in time");
        disconnect();
    }, true)
{
    // empty
}

SocketIoClient::~SocketIoClient()
{
    // Clear event handlers on disconnect.
    enqueue_([this]() {
        onConnectFn_ = nullptr;
        onDisconnectFn_ = nullptr;
        onConnectErrorFn_ = nullptr;
        eventFnMap_.clear();
    });
    
    // Note: not currently done in the underlying object due to
    // "pure virtual" function exceptions. Stopping the reconnect timer here
    // rather than in ~TcpConnectionHandler also keeps it from queueing a
    // connectImpl_() (whose onConnect_() is ours) after the wait below.
    stopReconnecting_();
    auto fut = disconnect();
    fut.wait();

    // Make absolutely sure there's nothing else in the queue before release.
    waitForAllTasksComplete_();
}

void SocketIoClient::setAuthDictionary(yyjson_mut_doc* authJson)
{
    // Render on the caller's thread and publish on the task thread, like every
    // other mutation here. The websocketpp open handler reads authObj_ while
    // it runs on the task thread (see connect()), so writing it on the
    // application thread raced with a connect or reconnect already in flight.
    auto tmp = yyjson_mut_write(authJson, 0, nullptr);
    std::string auth = (tmp != nullptr) ? std::string(tmp) : std::string("{}");
    if (tmp != nullptr)
    {
        free(tmp);
    }
    yyjson_mut_doc_free(authJson);

    enqueue_([this, auth]() { authObj_ = auth; });
}

void SocketIoClient::on(std::string const& eventName, SioMessageReceivedFn fn)
{
    enqueue_([this, eventName, fn = std::move(fn)]() {
        eventFnMap_[eventName] = fn;
    });
}

void SocketIoClient::emit(std::string const& eventName, yyjson_mut_val* params)
{
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* eventArray = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, eventArray);
    yyjson_mut_arr_add_str(doc, eventArray, eventName.c_str());
    yyjson_mut_arr_append(eventArray, params);

    auto outJson = yyjson_mut_write(doc, 0, nullptr);
    std::string msgToSend = std::string(SOCKET_IO_TX_PREFIX) + outJson;
    free(outJson);
    yyjson_mut_doc_free(doc);

    enqueue_([this, msgToSend]() {
        if (connection_)
        {
            connection_->send(msgToSend);
        }
    });
}

void SocketIoClient::emit(std::string const& eventName)
{
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* eventArray = yyjson_mut_arr(doc);
    yyjson_mut_doc_set_root(doc, eventArray);
    yyjson_mut_arr_add_str(doc, eventArray, eventName.c_str());

    auto outJson = yyjson_mut_write(doc, 0, nullptr);
    std::string msgToSend = std::string(SOCKET_IO_TX_PREFIX) + outJson;
    free(outJson);
    yyjson_mut_doc_free(doc);

    enqueue_([this, msgToSend]() {
        if (connection_)
        {
            connection_->send(msgToSend);
        }
    });
}

void SocketIoClient::setOnConnectFn(OnConnectionStateChangeFn fn)
{
    enqueue_([this, fn = std::move(fn)]() {
        onConnectFn_ = fn;
    });
}

void SocketIoClient::setOnDisconnectFn(OnConnectionStateChangeFn fn)
{
    enqueue_([this, fn = std::move(fn)]() {
        onDisconnectFn_ = fn;
    });
}

void SocketIoClient::setOnConnectErrorFn(OnConnectErrorFn fn)
{
    enqueue_([this, fn = std::move(fn)]() {
        onConnectErrorFn_ = fn;
    });
}

std::string SocketIoClient::connectErrorMessage_(const char* ptr, int length)
{
    // The payload is optionally a namespace ("/name,"), then the reason: an
    // object with a "message" field (protocol 5) or a bare string (protocol 4).
    std::string payload(ptr, length);
    if (!payload.empty() && payload[0] == '/')
    {
        auto comma = payload.find(',');
        payload = comma == std::string::npos ? std::string() : payload.substr(comma + 1);
    }

    std::string message;
    yyjson_doc* doc = yyjson_read(payload.c_str(), payload.size(), 0);
    if (doc != nullptr)
    {
        yyjson_val* root = yyjson_doc_get_root(doc);
        yyjson_val* msg = yyjson_is_obj(root) ? yyjson_obj_get(root, "message") : root;
        if (yyjson_is_str(msg))
        {
            // get_len, not just get_str: a \u0000 in the reason ends the
            // former, not the string.
            message.assign(yyjson_get_str(msg), yyjson_get_len(msg));
        }
        yyjson_doc_free(doc);
    }
    return message;
}

void SocketIoClient::onConnect_()
{
    // websocketpp: initialize logging
    client_.clear_access_channels(websocketpp::log::alevel::all);
    client_.set_access_channels(websocketpp::log::alevel::connect);
    client_.set_access_channels(websocketpp::log::alevel::disconnect);
    client_.set_access_channels(websocketpp::log::alevel::app);
    
    // Register message handler
    client_.set_message_handler(bind(&SocketIoClient::handleWebsocketRequest_, this, &client_, ::_1, ::_2));
    
    // Register open handler
    client_.set_open_handler([&](websocketpp::connection_hdl const&) {
        std::string namespaceOpen = "40";
        namespaceOpen += authObj_;
        
        connection_->send(namespaceOpen);
    });
    
    // Register fail handler
    client_.set_fail_handler([&](websocketpp::connection_hdl const&) {
        disconnect();
    });
    
    // Register write handler
    client_.set_write_handler([&](websocketpp::connection_hdl const&, char const *buf, size_t len) {
        send(buf, len);
        return websocketpp::lib::error_code();
    });
    
    // "Start" connection
    websocketpp::lib::error_code ec;
    std::stringstream ss;
    ss << "ws://" << host_ << ":" << port_ << "/socket.io/?EIO=4&transport=websocket";
    connection_ = client_.get_connection(ss.str(), ec);
    if (!connection_)
    {
        log_warn("could not create the websocket connection to %s port %d: %s", host_.c_str(), port_, ec.message().c_str());
        return;
    }
    client_.connect(connection_);
}

void SocketIoClient::onDisconnect_()
{
    if (connection_)
    {
        connection_->eof();
    }

    pingTimer_.stop();
    
    if (onDisconnectFn_)
    {
        onDisconnectFn_();
    }
}

void SocketIoClient::onReceive_(char* buf, int length)
{
    // Runs on the worker thread, queued behind the onConnect_() that created
    // connection_ (connectImpl_() queues that before it starts the receive
    // thread), so it's only null here if get_connection() failed.
    if (connection_)
    {
        connection_->read_some(buf, length);
    }
}

void SocketIoClient::handleWebsocketRequest_(WebSocketClient*, websocketpp::connection_hdl const&, message_ptr const& msg)
{
    if (msg->get_opcode() == websocketpp::frame::opcode::text)
    {
        std::string body = msg->get_payload();
        handleEngineIoMessage_((char*)body.c_str(), body.size());
    }
}

void SocketIoClient::handleEngineIoMessage_(char* ptr, int length)
{
    // The frame comes straight off the wire: it is not NUL terminated at
    // `length`, so nothing here may read past it (strlen() did, and ran off the
    // end of the caller's buffer -- ASan heap-buffer-overflow).
    if (ptr == nullptr || length <= 0)
    {
        return;
    }

    switch(ptr[0])
    {
        case '0':
        {
            log_info("engine.io open");

            // "open" -- ready to receive socket.io messages
            // Grab ping timings and start ping timer
            yyjson_doc* sessionInfo = yyjson_read(ptr + 1, (size_t)(length - 1), 0);
            if (sessionInfo == nullptr)
            {
                // Not JSON we can use: treat it the way the transport treats
                // anything invalid.
                log_warn("invalid session info from engine.io -- reconnecting");
                disconnect();
                break;
            }

            yyjson_val* rootVal = yyjson_doc_get_root(sessionInfo);
            auto pingInterval = yyjson_obj_get(rootVal, "pingInterval");
            auto pingTimeout = yyjson_obj_get(rootVal, "pingTimeout");

            // Missing/zero/negative timings would make the watchdog fire
            // immediately, so keep the built-in interval in that case. Each
            // value is clamped before the sum (done in 64 bits), so two huge
            // ones from the server can't overflow it.
            auto clampMs = [](yyjson_val* val) -> int64_t {
                int64_t ms = yyjson_is_int(val) ? yyjson_get_sint(val) : 0;
                return ms < 0 ? 0 : (ms > INT_MAX ? INT_MAX : ms);
            };
            int64_t pingMs = clampMs(pingInterval) + clampMs(pingTimeout);
            pingTimer_.setTimeout(
                pingMs > 0 && pingMs <= INT_MAX ? (int)pingMs : DEFAULT_PING_TIMER_INTERVAL_MS);
            pingTimer_.start();

            yyjson_doc_free(sessionInfo);
            break;
        }
        case '1':
        {
            log_info("engine.io close");

            // "close" -- we're being closed.
            disconnect();
            break;
        }
        case '2':
        {
            //log_info("engine.io ping");

            // "ping" -- send pong
            // Guarded like onDisconnect_'s: a frame can reach this parser
            // before connection_ exists (UBSan: member call on a null pointer).
            if (connection_)
            {
                connection_->send("3");
            }
            pingTimer_.restart();
            break;
        }
        case '4':
        {
            // "message" -- process socket.io message
            handleSocketIoMessage_(ptr + 1, length - 1);
            break;
        }
        default:
            // ignore all others as they're related to transport upgrades, but if we got
            // something invalid, we should treat it as a disconnection.
            // Cast first: isdigit() is undefined for a negative char, and wire
            // data is full of them (0x80 and above).
            if (!isdigit((unsigned char)ptr[0]))
            {
                log_warn("invalid data received from engine.io -- reconnecting");

                // "close" -- we're being closed
                disconnect();
            }
            break;
    }
}

void SocketIoClient::fireEvent(std::string const& eventName, yyjson_val* params)
{
    // find(), not operator[]: the latter inserts a null entry for every name
    // that isn't registered, so a server (or anything spoofing one on this
    // unencrypted ws:// connection) naming a fresh event in each frame grows
    // the map without bound.
    auto handler = eventFnMap_.find(eventName);
    if (handler != eventFnMap_.end() && handler->second)
    {
        (handler->second)(params); // eventArgs is nullptr if not provided
    }
}

void SocketIoClient::handleSocketIoMessage_(char* ptr, int length)
{
    // As in handleEngineIoMessage_: the payload is only valid up to `length`,
    // so parse with that rather than strlen().
    if (ptr == nullptr || length <= 0)
    {
        return;
    }

    switch(ptr[0])
    {
        case '0':
        {
            log_info("socket.io connect");

            // connection successful
            if (onConnectFn_)
            {
                onConnectFn_();
            }
            
            break;
        }
        case '2':
        {
            // event received from server (owned by the task, so that it's
            // freed even if the task never runs)
            std::shared_ptr<yyjson_doc> eventDoc(
                yyjson_read(ptr + 1, (size_t)(length - 1), 0), yyjson_doc_free);
            if (eventDoc != nullptr)
            {
                enqueue_([this, eventDoc]() {
                    yyjson_val* eventRoot = yyjson_doc_get_root(eventDoc.get());
                    yyjson_val* eventName = yyjson_arr_get(eventRoot, 0);
                    yyjson_val* eventArgs = yyjson_arr_get(eventRoot, 1);

                    if (eventName != nullptr)
                    {
                        auto eventStr = yyjson_get_str(eventName);
                        if (eventStr != nullptr)
                        {
                            std::string eventNameStr = yyjson_get_str(eventName);
                            fireEvent(eventNameStr, eventArgs);
                        }
                    }
                });
            }
            break;
        }
        case '1':
        {
            // The server disconnected us from the namespace. A python-socketio
            // server made with always_connect=True, as FreeDV Reporter's is,
            // refuses a connection this way instead of with CONNECT_ERROR: it
            // acknowledges the connection ("40"), then disconnects it with the
            // reason ("41{...}"). So a reason means a refusal. With or without
            // one, nothing more arrives on this connection, so close it and
            // retry.
            std::string message = connectErrorMessage_(ptr + 1, length - 1);
            if (length > 1)
            {
                log_warn("socket.io connection refused: %s", message.empty() ? "(no reason given)" : message.c_str());
                if (onConnectErrorFn_)
                {
                    onConnectErrorFn_(message);
                }
            }
            else
            {
                log_warn("socket.io disconnected by the server -- reconnecting");
            }
            disconnect();
            break;
        }
        case '4':
        {
            // error connecting to namespace: the server refused us. Say why,
            // then close the connection and retry.
            std::string message = connectErrorMessage_(ptr + 1, length - 1);
            log_warn("socket.io connection refused: %s", message.empty() ? "(no reason given)" : message.c_str());
            if (onConnectErrorFn_)
            {
                onConnectErrorFn_(message);
            }
            disconnect();
            break;
        }
        default:
        {
            // current server doesn't use anything else, so ignore.
            break;
        }
    }
}
