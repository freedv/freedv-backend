//=========================================================================
// Name:            SocketIoClient.h
// Purpose:         Handler for socket.io connections.
//
// Authors:         Mooneer Salem
// License:
//
//  All rights reserved.
//
//  This library is free software; you can redistribute it and/or modify
//  it under the terms of the GNU Lesser General Public License version 2.1,
//  as published by the Free Software Foundation.  This library is
//  distributed in the hope that it will be useful, but WITHOUT ANY
//  WARRANTY; without even the implied warranty of MERCHANTABILITY or
//  FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
//  License for more details.
//
//  You should have received a copy of the GNU Lesser General Public License
//  along with this library; if not, see <http://www.gnu.org/licenses/>.
//
//=========================================================================

#ifndef SOCKET_IO_CLIENT_H
#define SOCKET_IO_CLIENT_H

#include <map>
#include "websocketpp_config.h"
#include <websocketpp/client.hpp>

#include "TcpConnectionHandler.h"
#include "yyjson.h"

class SocketIoClient : public TcpConnectionHandler
{
public:
    using SioMessageReceivedFn = std::function<void(yyjson_val*)>;
    using OnConnectionStateChangeFn = std::function<void()>;

    // The server refused the connection: socket.io CONNECT_ERROR, or a
    // DISCONNECT with a reason right after the connection's acknowledged (how
    // a python-socketio server made with always_connect=True refuses). The
    // argument is the reason, or empty if it didn't give one.
    using OnConnectErrorFn = std::function<void(std::string const&)>;
    
    SocketIoClient();
    virtual ~SocketIoClient();
    
    void setAuthDictionary(yyjson_mut_doc* authJson);
    void on(std::string const& eventName, SioMessageReceivedFn fn);
    void emit(std::string const& eventName, yyjson_mut_val* params);
    void emit(std::string const& eventName);
    
    void setOnConnectFn(OnConnectionStateChangeFn fn);
    void setOnDisconnectFn(OnConnectionStateChangeFn fn);

    // Called on the client's thread before the connection is closed (and, if
    // reconnecting is enabled, retried). Changing the auth dictionary from
    // here takes effect for that retry.
    void setOnConnectErrorFn(OnConnectErrorFn fn);
    
    void fireEvent(std::string const& eventName, yyjson_val* params);
    
protected:
    virtual void onConnect_() override;
    virtual void onDisconnect_() override;
    virtual void onReceive_(char* buf, int length) override;
        
private:
    // Grants the unit tests access to the engine.io/socket.io frame parsers,
    // which are otherwise only reachable through a live websocket.
    friend class SocketIoClientTest;
    using WebSocketClient = websocketpp::client<websocketpp::config::custom_config>;
    using message_ptr = WebSocketClient::message_ptr;
    
    std::string authObj_;
    WebSocketClient client_;
    WebSocketClient::connection_ptr connection_;
    std::map<std::string, SioMessageReceivedFn> eventFnMap_;
    OnConnectionStateChangeFn onConnectFn_;
    OnConnectionStateChangeFn onDisconnectFn_;
    OnConnectErrorFn onConnectErrorFn_;
    ThreadedTimer pingTimer_;
    
    void handleWebsocketRequest_(WebSocketClient* s, websocketpp::connection_hdl const& hdl, message_ptr const& msg);
    void handleSocketIoMessage_(char* ptr, int length);
    void handleEngineIoMessage_(char* ptr, int length);

    // The reason in a CONNECT_ERROR packet's payload (after the "4").
    static std::string connectErrorMessage_(const char* ptr, int length);
};

#endif // SOCKET_IO_CLIENT_H
