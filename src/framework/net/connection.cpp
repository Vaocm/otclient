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
#ifndef __EMSCRIPTEN__

#include "connection.h"

#include "framework/util/stats.h"
#include "framework/core/graphicalapplication.h"

#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXSocketTLSOptions.h>
#ifdef ANDROID
#include "framework/core/resourcemanager.h"
#endif
#include <thread>

asio::io_service g_ioService;
std::list<std::shared_ptr<asio::streambuf>> Connection::m_outputStreams;

Connection::Connection() :
    m_readTimer(g_ioService),
    m_writeTimer(g_ioService),
    m_delayedWriteTimer(g_ioService),
    m_resolver(g_ioService),
    m_socket(g_ioService)
{
}

Connection::~Connection()
{
#ifndef NDEBUG
    assert(!g_app.isTerminated());
#endif
    close();
}

void Connection::poll()
{
	// reset must always be called prior to poll
	AutoStat s(STATS_MAIN, "PollConnection");
    g_ioService.reset();
    g_ioService.poll();
}

void Connection::terminate()
{
    g_ioService.stop();
    m_outputStreams.clear();
}

void Connection::close()
{
    if (!m_connected && !m_connecting)
        return;

    if (m_wsMode) {
        // flush send data before disconnecting on clean connections
        if (m_connected && !m_error)
            wsFlush();

        m_connecting = false;
        m_connected = false;
        m_connectCallback = nullptr;
        m_errorCallback = nullptr;
        m_recvCallback = nullptr;
        m_wsReadMode = WsRead::None;
        m_readTimer.cancel();
        m_wsInput.clear();
        m_wsOutput.clear();
        wsStop();
        return;
    }

    // flush send data before disconnecting on clean connections
    if (m_connected && !m_error && m_outputStream)
        internal_write();

    m_connecting = false;
    m_connected = false;
    m_connectCallback = nullptr;
    m_errorCallback = nullptr;
    m_recvCallback = nullptr;

    m_resolver.cancel();
    m_readTimer.cancel();
    m_writeTimer.cancel();
    m_delayedWriteTimer.cancel();

    if (m_socket.is_open()) {
        std::error_code ec;
        m_socket.shutdown(asio::ip::tcp::socket::shutdown_both, ec);
        m_socket.close();
    }
}

void Connection::connect(const std::string_view host, const uint16_t port, const std::function<void()>& connectCallback)
{
    m_connected = false;
    m_connecting = true;
    m_error.clear();
    m_connectCallback = connectCallback;

    const asio::ip::tcp::resolver::query query(host.data(), stdext::unsafe_cast<std::string>(port));
    m_resolver.async_resolve(query, [capture0 = asConnection()](auto&& error, auto&& endpointIterator) {
        capture0->onResolve(std::move(error), std::move(endpointIterator));
    });

    m_readTimer.cancel();
    m_readTimer.expires_after(std::chrono::seconds(static_cast<uint32_t>(READ_TIMEOUT)));
    m_readTimer.async_wait([capture0 = asConnection()](auto&& error) {
        capture0->onTimeout(std::move(error));
    });
}

void Connection::internal_connect(const asio::ip::basic_resolver<asio::ip::tcp>::iterator& endpointIterator)
{
    m_socket.async_connect(*endpointIterator, [capture0 = asConnection()](auto&& PH1) {
        capture0->onConnect(std::forward<decltype(PH1)>(PH1));
    });

    m_readTimer.cancel();
    m_readTimer.expires_from_now(asio::chrono::seconds(static_cast<uint32_t>(READ_TIMEOUT)));
    m_readTimer.async_wait([capture0 = asConnection()](auto&& PH1) {
        capture0->onTimeout(std::forward<decltype(PH1)>(PH1));
    });
}

void Connection::write(const uint8_t* buffer, const size_t size)
{
    if (!m_connected)
        return;

    if (m_wsMode) {
        // like the TCP path: collect what is written this tick and send it as one message
        m_wsOutput.append(reinterpret_cast<const char*>(buffer), size);
        if (!m_wsFlushQueued) {
            m_wsFlushQueued = true;
            std::weak_ptr<Connection> weak = asConnection();
            asio::post(g_ioService, [weak] {
                if (const auto self = weak.lock()) {
                    self->m_wsFlushQueued = false;
                    self->wsFlush();
                }
            });
        }
        return;
    }

    // we can't send the data right away, otherwise we could create tcp congestion
    if (!m_outputStream) {
        if (!m_outputStreams.empty()) {
            m_outputStream = m_outputStreams.front();
            m_outputStreams.pop_front();
        } else
            m_outputStream = std::make_shared<asio::streambuf>();

        m_delayedWriteTimer.cancel();
        m_delayedWriteTimer.expires_from_now(asio::chrono::milliseconds(0));
        m_delayedWriteTimer.async_wait([capture0 = asConnection()](auto&& PH1) {
            capture0->onCanWrite(std::forward<decltype(PH1)>(PH1));
        });
    }

    std::ostream os(m_outputStream.get());
    os.write((const char*)buffer, size);
    os.flush();
}

void Connection::internal_write()
{
    if (!m_connected)
        return;

    std::shared_ptr<asio::streambuf> outputStream = m_outputStream;
    m_outputStream = nullptr;

    async_write(m_socket,
                *outputStream,
                [capture0 = asConnection(), outputStream](auto&& PH1, auto&& PH2) {
        capture0->onWrite(std::forward<decltype(PH1)>(PH1), std::forward<decltype(PH2)>(PH2), outputStream);
    });

    m_writeTimer.cancel();
    m_writeTimer.expires_from_now(asio::chrono::seconds(static_cast<uint32_t>(WRITE_TIMEOUT)));
    m_writeTimer.async_wait([capture0 = asConnection()](auto&& PH1) {
        capture0->onTimeout(std::forward<decltype(PH1)>(PH1));
    });
}

void Connection::read(const uint16_t bytes, const RecvCallback& callback)
{
    if (!m_connected)
        return;

    if (m_wsMode)
        return wsArmRead(WsRead::Exact, bytes, {}, callback);

    m_recvCallback = callback;

    async_read(m_socket,
               m_inputStream.prepare(bytes),
               [capture0 = asConnection()](auto&& PH1, auto&& PH2) {
        capture0->onRecv(std::forward<decltype(PH1)>(PH1), std::forward<decltype(PH2)>(PH2));
    });

    m_readTimer.cancel();
    m_readTimer.expires_from_now(asio::chrono::seconds(static_cast<uint32_t>(READ_TIMEOUT)));
    m_readTimer.async_wait([capture0 = asConnection()](auto&& PH1) {
        capture0->onTimeout(std::forward<decltype(PH1)>(PH1));
    });
}

void Connection::read_until(const std::string_view what, const RecvCallback& callback)
{
    if (!m_connected)
        return;

    if (m_wsMode)
        return wsArmRead(WsRead::Until, 0, what, callback);

    m_recvCallback = callback;

    async_read_until(m_socket,
                     m_inputStream,
                     what,
                     [capture0 = asConnection()](auto&& PH1, auto&& PH2) {
        capture0->onRecv(std::forward<decltype(PH1)>(PH1), std::forward<decltype(PH2)>(PH2));
    });

    m_readTimer.cancel();
    m_readTimer.expires_from_now(asio::chrono::seconds(static_cast<uint32_t>(READ_TIMEOUT)));
    m_readTimer.async_wait([capture0 = asConnection()](auto&& PH1) {
        capture0->onTimeout(std::forward<decltype(PH1)>(PH1));
    });
}

void Connection::read_some(const RecvCallback& callback)
{
    if (!m_connected)
        return;

    if (m_wsMode)
        return wsArmRead(WsRead::Some, 0, {}, callback);

    m_recvCallback = callback;

    m_socket.async_read_some(m_inputStream.prepare(RECV_BUFFER_SIZE),
                             [capture0 = asConnection()](auto&& PH1, auto&& PH2) {
        capture0->onRecv(std::forward<decltype(PH1)>(PH1), std::forward<decltype(PH2)>(PH2));
    });

    m_readTimer.cancel();
    m_readTimer.expires_from_now(asio::chrono::seconds(static_cast<uint32_t>(READ_TIMEOUT)));
    m_readTimer.async_wait([capture0 = asConnection()](auto&& PH1) {
        capture0->onTimeout(std::forward<decltype(PH1)>(PH1));
    });
}

void Connection::onResolve(const std::error_code& error, const asio::ip::basic_resolver<asio::ip::tcp>::iterator&
                           endpointIterator)
{
    m_readTimer.cancel();

    if (error == asio::error::operation_aborted || !m_connecting)
        return;

    if (!error)
        internal_connect(endpointIterator);
    else
        handleError(error);
}

void Connection::onConnect(const std::error_code& error)
{
    m_readTimer.cancel();
    m_activityTimer.restart();

    if (error == asio::error::operation_aborted)
        return;

    if (!error) {
        m_connected = true;

        // disable nagle's algorithm, this make the game play smoother
        const asio::ip::tcp::no_delay option(true);
        m_socket.set_option(option);

        if (m_connectCallback)
            m_connectCallback();
    } else
        handleError(error);

    m_connecting = false;
}

void Connection::onCanWrite(const std::error_code& error)
{
    m_delayedWriteTimer.cancel();

    if (error == asio::error::operation_aborted)
        return;

    if (m_connected)
        internal_write();
}

void Connection::onWrite(const std::error_code& error, size_t, const std::shared_ptr<asio::streambuf>&
                         outputStream)
{
    m_writeTimer.cancel();

    if (error == asio::error::operation_aborted)
        return;

    // free output stream and store for using it again later
    outputStream->consume(outputStream->size());
    m_outputStreams.emplace_back(outputStream);

    if (m_connected && error)
        handleError(error);
}

void Connection::onRecv(const std::error_code& error, const size_t recvSize)
{
    m_readTimer.cancel();
    m_activityTimer.restart();

    if (error == asio::error::operation_aborted)
        return;

    if (m_connected) {
        if (!error) {
            if (m_recvCallback) {
                const auto* header = asio::buffer_cast<const char*>(m_inputStream.data());
                m_recvCallback((uint8_t*)header, recvSize);
            }
        } else
            handleError(error);
    }

    if (!error)
        m_inputStream.consume(recvSize);
}

void Connection::onTimeout(const std::error_code& error)
{
    if (error == asio::error::operation_aborted)
        return;

    handleError(asio::error::timed_out);
}

void Connection::handleError(const std::error_code& error)
{
    if (error == asio::error::operation_aborted)
        return;

    m_error = error;
    if (m_errorCallback)
        m_errorCallback(error);
    if (m_connected || m_connecting)
        close();
}

int Connection::getIp()
{
    if (m_wsMode)
        return 0; // the peer is Cloudflare, not the game server

    std::error_code error;
    const asio::ip::tcp::endpoint ip = m_socket.remote_endpoint(error);
    if (!error)
        return asio::detail::socket_ops::host_to_network_long(ip.address().to_v4().to_ulong());

    g_logger.error("Getting remote ip");
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Soul Eater: WebSocket mode for the Cloudflare tunnel.
//
// The tunnel forwards the game's TCP byte stream unchanged, so this only has to turn WebSocket
// messages back into a byte stream and serve the same read()/read_some()/write() calls the
// protocol already makes. ixwebsocket runs its own thread; every callback is posted to g_ioService
// so all state below is touched only from Connection::poll(), like the TCP path.
// ---------------------------------------------------------------------------------------------

void Connection::connectWebSocket(const std::string_view url, const std::string_view fallbackHost, const uint16_t fallbackPort, const std::function<void()>& connectCallback)
{
    m_wsMode = true;
    m_connected = false;
    m_connecting = true;
    m_error.clear();
    m_connectCallback = connectCallback;
    m_wsFallbackHost = std::string(fallbackHost);
    m_wsFallbackPort = fallbackPort;
    m_wsInput.clear();
    m_wsOutput.clear();
    m_wsReadMode = WsRead::None;

    auto ws = std::make_shared<ix::WebSocket>();
    ws->setUrl(std::string(url));
    ws->disableAutomaticReconnection(); // the game's own reconnect logic decides
    ws->disablePerMessageDeflate();     // game packets are already small; compression only adds delay
    ws->setHandshakeTimeout(10);
    ws->setPingInterval(30);            // keeps idle players alive through Cloudflare (100 s idle limit)

    ix::SocketTLSOptions tlsOptions; // certificate is checked against the system list
#ifdef ANDROID
    // Android has no system CA list for OpenSSL: use the cacert.pem shipped with the game files
    tlsOptions.caFile = g_resources.getBaseDir() + "/game_data/cacert.pem";
#endif
    ws->setTLSOptions(tlsOptions);

    std::weak_ptr<Connection> weak = asConnection();
    ws->setOnMessageCallback([weak](const ix::WebSocketMessagePtr& msg) {
        // WebSocket thread: never lock the Connection here, only post to the network thread
        if (!msg)
            return;
        switch (msg->type) {
            case ix::WebSocketMessageType::Open:
                asio::post(g_ioService, [weak] {
                    if (const auto self = weak.lock())
                        self->wsOnOpen();
                });
                break;
            case ix::WebSocketMessageType::Message: {
                std::string data = msg->str;
                asio::post(g_ioService, [weak, data = std::move(data)]() mutable {
                    if (const auto self = weak.lock())
                        self->wsOnData(std::move(data));
                });
                break;
            }
            case ix::WebSocketMessageType::Error: {
                std::string reason = "error: " + msg->errorInfo.reason;
                asio::post(g_ioService, [weak, reason = std::move(reason)] {
                    if (const auto self = weak.lock())
                        self->wsOnClosed(reason);
                });
                break;
            }
            case ix::WebSocketMessageType::Close: {
                std::string reason = "closed " + std::to_string(msg->closeInfo.code) + " " + msg->closeInfo.reason;
                // 1000 = the server ended the session normally (logout, kick): same as a clean TCP close
                const bool clean = msg->closeInfo.code == 1000;
                asio::post(g_ioService, [weak, reason = std::move(reason), clean] {
                    if (const auto self = weak.lock())
                        self->wsOnClosed(reason, clean);
                });
                break;
            }
            default:
                break;
        }
    });

    m_ws = ws;
    ws->start();

    m_readTimer.cancel();
    m_readTimer.expires_after(std::chrono::seconds(static_cast<uint32_t>(READ_TIMEOUT)));
    m_readTimer.async_wait([capture0 = asConnection()](auto&& error) {
        capture0->onTimeout(std::move(error));
    });
}

void Connection::wsOnOpen()
{
    if (!m_wsMode || !m_connecting)
        return;

    m_readTimer.cancel();
    m_activityTimer.restart();
    m_connected = true;
    g_logger.info("Connected to the game server through the WebSocket tunnel");

    if (m_connectCallback)
        m_connectCallback();

    m_connecting = false;
}

void Connection::wsOnData(std::string&& data)
{
    if (!m_wsMode || !m_connected || data.empty())
        return;

    m_activityTimer.restart();
    if (m_wsInput.empty())
        m_wsInput = std::move(data);
    else
        m_wsInput.append(data);
    wsDeliver();
}

void Connection::wsOnClosed(const std::string& reason, const bool clean)
{
    if (!m_wsMode)
        return;

    // Could not open the WebSocket at all: try the normal direct connection instead
    if (m_connecting && !m_connected && !m_wsFallbackHost.empty() && m_wsFallbackPort != 0) {
        g_logger.warning("WebSocket tunnel unavailable (" + reason + "), using direct connection");
        wsStop();
        m_wsMode = false;
        const auto callback = m_connectCallback;
        connect(m_wsFallbackHost, m_wsFallbackPort, callback);
        return;
    }

    if (m_connected || m_connecting) {
        if (clean && m_connected) {
            // like TCP end-of-file: the game treats it as a normal disconnect, no error window
            handleError(asio::error::eof);
            return;
        }
        g_logger.warning("WebSocket tunnel connection lost (" + reason + ")");
        handleError(asio::error::connection_reset);
    }
}

void Connection::wsArmRead(const WsRead mode, const uint16_t bytes, const std::string_view delimiter, const RecvCallback& callback)
{
    m_recvCallback = callback;
    m_wsReadMode = mode;
    m_wsReadBytes = bytes;
    m_wsDelimiter = std::string(delimiter);

    m_readTimer.cancel();
    m_readTimer.expires_from_now(asio::chrono::seconds(static_cast<uint32_t>(READ_TIMEOUT)));
    m_readTimer.async_wait([capture0 = asConnection()](auto&& PH1) {
        capture0->onTimeout(std::forward<decltype(PH1)>(PH1));
    });

    // Deliver on the next poll step, never from inside the caller: the protocol arms the next read
    // from its read callback, and answering synchronously would nest one call per buffered packet.
    if (!m_wsDeliverQueued) {
        m_wsDeliverQueued = true;
        std::weak_ptr<Connection> weak = asConnection();
        asio::post(g_ioService, [weak] {
            if (const auto self = weak.lock()) {
                self->m_wsDeliverQueued = false;
                self->wsDeliver();
            }
        });
    }
}

void Connection::wsDeliver()
{
    if (!m_wsMode || !m_connected || m_wsReadMode == WsRead::None || !m_recvCallback)
        return;

    size_t take = 0;
    switch (m_wsReadMode) {
        case WsRead::Exact:
            if (m_wsInput.size() < m_wsReadBytes)
                return;
            take = m_wsReadBytes;
            break;
        case WsRead::Some:
            if (m_wsInput.empty())
                return;
            take = std::min<size_t>(m_wsInput.size(), UINT16_MAX); // the callback size is 16-bit
            break;
        case WsRead::Until: {
            const size_t pos = m_wsInput.find(m_wsDelimiter);
            if (pos == std::string::npos)
                return;
            take = std::min<size_t>(pos + m_wsDelimiter.size(), UINT16_MAX);
            break;
        }
        default:
            return;
    }

    m_wsChunk.assign(m_wsInput.begin(), m_wsInput.begin() + static_cast<std::ptrdiff_t>(take));
    m_wsInput.erase(0, take);
    m_wsReadMode = WsRead::None;
    m_readTimer.cancel();
    m_activityTimer.restart();

    const auto callback = m_recvCallback;
    callback(m_wsChunk.data(), static_cast<uint16_t>(take));
}

void Connection::wsFlush()
{
    if (m_wsOutput.empty() || !m_ws || !m_connected)
        return;

    std::string out;
    out.swap(m_wsOutput);
    m_ws->sendBinary(out);
}

void Connection::wsStop()
{
    if (!m_ws)
        return;

    // ix::WebSocket::stop() waits for its worker thread (and the close handshake). Do that off the
    // main thread so a dead link can never freeze the client.
    std::shared_ptr<ix::WebSocket> ws = std::move(m_ws);
    m_ws.reset();
    std::thread([ws] { ws->stop(); }).detach();
}

#endif