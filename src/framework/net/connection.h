/*
 * Copyright (c) 2010-2026 OTClient <https://github.com/edubart/otclient>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#pragma once
#ifndef __EMSCRIPTEN__
#include "declarations.h"

#include <framework/luaengine/luaobject.h>

namespace ix { class WebSocket; }

class Connection final : public LuaObject
{
    using ErrorCallback = std::function<void(const std::error_code&)>;
    using RecvCallback = std::function<void(uint8_t*, uint16_t)>;

    enum
    {
        READ_TIMEOUT = 30,
        WRITE_TIMEOUT = 30,
        SEND_BUFFER_SIZE = 65536,
        RECV_BUFFER_SIZE = 65536
    };

public:
    Connection();
    ~Connection() override;

    static void poll();
    static void terminate();

    void connect(std::string_view host, uint16_t port, const std::function<void()>& connectCallback);
    // Soul Eater: game traffic through the Cloudflare WebSocket tunnel (wss://...). The stream is the
    // same bytes as plain TCP. If the WebSocket cannot be opened, falls back to plain TCP host:port.
    void connectWebSocket(std::string_view url, std::string_view fallbackHost, uint16_t fallbackPort, const std::function<void()>& connectCallback);
    bool isWebSocket() const { return m_wsMode; }
    void close();

    void write(const uint8_t* buffer, size_t size);
    void read(uint16_t bytes, const RecvCallback& callback);
    void read_until(std::string_view what, const RecvCallback& callback);
    void read_some(const RecvCallback& callback);

    void setErrorCallback(const ErrorCallback& errorCallback) { m_errorCallback = errorCallback; }

    int getIp();
    std::error_code getError() const { return m_error; }
    bool isConnecting() const { return m_connecting; }
    bool isConnected() const { return m_connected; }
    ticks_t getElapsedTicksSinceLastRead() const { return m_connected ? m_activityTimer.elapsed_millis() : -1; }

    ConnectionPtr asConnection() { return static_self_cast<Connection>(); }

protected:
    void internal_connect(const asio::ip::basic_resolver<asio::ip::tcp>::iterator& endpointIterator);
    void internal_write();
    void onResolve(const std::error_code& error, const asio::ip::tcp::resolver::iterator& endpointIterator);
    void onConnect(const std::error_code& error);
    void onCanWrite(const std::error_code& error);
    void onWrite(const std::error_code& error, size_t writeSize, const std::shared_ptr<asio::streambuf>&
                 outputStream);
    void onRecv(const std::error_code& error, size_t recvSize);
    void onTimeout(const std::error_code& error);
    void handleError(const std::error_code& error);

    std::function<void()> m_connectCallback;
    ErrorCallback m_errorCallback;
    RecvCallback m_recvCallback;

    asio::basic_waitable_timer<std::chrono::high_resolution_clock> m_readTimer;
    asio::basic_waitable_timer<std::chrono::high_resolution_clock> m_writeTimer;
    asio::basic_waitable_timer<std::chrono::high_resolution_clock> m_delayedWriteTimer;
    asio::ip::tcp::resolver m_resolver;
    asio::ip::tcp::socket m_socket;

    static std::list<std::shared_ptr<asio::streambuf>> m_outputStreams;
    std::shared_ptr<asio::streambuf> m_outputStream;
    asio::streambuf m_inputStream;
    bool m_connected{ false };
    bool m_connecting{ false };
    std::error_code m_error;
    stdext::timer m_activityTimer;

    // --- WebSocket mode (Soul Eater Cloudflare tunnel) ---
    enum class WsRead : uint8_t { None, Exact, Some, Until };

    void wsOnOpen();
    void wsOnData(std::string&& data);
    void wsOnClosed(const std::string& reason, bool clean = false);
    void wsArmRead(WsRead mode, uint16_t bytes, std::string_view delimiter, const RecvCallback& callback);
    void wsDeliver();
    void wsFlush();
    void wsStop();

    bool m_wsMode{ false };
    std::shared_ptr<ix::WebSocket> m_ws;
    std::string m_wsInput;       // received bytes not yet handed to the protocol
    std::string m_wsOutput;      // bytes written this tick, sent as one WebSocket message
    std::vector<uint8_t> m_wsChunk; // bytes handed to the current read callback
    WsRead m_wsReadMode{ WsRead::None };
    uint16_t m_wsReadBytes{ 0 };
    std::string m_wsDelimiter;
    bool m_wsDeliverQueued{ false };
    bool m_wsFlushQueued{ false };
    std::string m_wsFallbackHost;
    uint16_t m_wsFallbackPort{ 0 };

    friend class Server;
};
#endif
