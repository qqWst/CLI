#include "server.h"

#include "../net/socket_utils.h"

#include <array>
#include <cerrno>
#include <iostream>
#include <poll.h>
#include <stdexcept>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace taskctl {
namespace server {
namespace {

void log(LogLevel configured, LogLevel level, const std::string& message) {
    if (static_cast<int>(level) > static_cast<int>(configured)) return;
    const char* name = "INFO";
    if (level == LogLevel::ERROR) name = "ERROR";
    if (level == LogLevel::DEBUG) name = "DEBUG";
    std::cerr << '[' << name << "] " << message << '\n';
}

}  // namespace

TcpServer::TcpServer(ServerConfig config, std::unordered_set<std::string> tokens)
    : config_(std::move(config)), manager_(config_.stateFile),
      dispatcher_(manager_, config_.protectedMode, std::move(tokens),
                  config_.maxPayload) {}

TcpServer::~TcpServer() { stopAndJoin(); }

void TcpServer::run(const volatile std::sig_atomic_t& stopRequested) {
    listenSocket_ = net::listenTcp(config_.listenAddress);
    std::cout << "LISTENING " << config_.listenAddress << std::endl;

    while (stopRequested == 0) {
        pollfd event{};
        event.fd = listenSocket_;
        event.events = POLLIN;
        const int ready = ::poll(&event, 1, 250);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) throw std::runtime_error("poll failed: " + net::lastSocketError());
        if (ready > 0 && (event.revents & POLLIN)) acceptClient();
        reapFinishedWorkers();
    }

    stopAndJoin();
    std::cout << "Server stopped.\n";
}

void TcpServer::acceptClient() {
    const int socket = ::accept(listenSocket_, nullptr, nullptr);
    if (socket < 0) {
        if (errno != EINTR) log(config_.logLevel, LogLevel::ERROR,
                                "accept failed: " + net::lastSocketError());
        return;
    }

    try {
        net::setSocketTimeouts(socket, config_.clientTimeoutMs);
        {
            std::lock_guard<std::mutex> lock(socketsMutex_);
            activeSockets_.insert(socket);
        }
        workers_.push_back({socket, std::thread()});
        workers_.back().thread = std::thread([this, socket] {
            try {
                serveClient(socket);
            } catch (const std::exception& error) {
                log(config_.logLevel, LogLevel::DEBUG, error.what());
            }
            {
                std::lock_guard<std::mutex> lock(socketsMutex_);
                activeSockets_.erase(socket);
            }
            ::shutdown(socket, SHUT_RDWR);
            net::closeSocket(socket);
        });
    } catch (const std::exception& error) {
        {
            std::lock_guard<std::mutex> lock(socketsMutex_);
            activeSockets_.erase(socket);
        }
        net::closeSocket(socket);
        log(config_.logLevel, LogLevel::ERROR, error.what());
        if (!workers_.empty() && workers_.back().socket == socket &&
            !workers_.back().thread.joinable())
            workers_.pop_back();
    }
}

void TcpServer::serveClient(int socket) {
    SessionState session;
    while (true) {
        std::array<std::uint8_t, protocol::kHeaderSize> headerBytes{};
        if (!net::receiveExact(socket, headerBytes.data(), headerBytes.size())) return;

        protocol::Header header;
        try {
            header = protocol::decodeHeader(headerBytes.data(), headerBytes.size());
        } catch (const protocol::ProtocolError&) {
            return;  // Without a valid header, there is no safe reply address.
        }

        protocol::Frame request;
        request.version = header.version;
        request.messageType = header.messageType;
        request.command = header.command;
        request.requestId = header.requestId;
        if (header.payloadLength > config_.maxPayload) {
            const auto result = dispatcher_.reject(
                request, protocol::ErrorCode::MESSAGE_TOO_LARGE,
                "Frame payload exceeds the configured limit.", true);
            const auto bytes = protocol::encodeFrame(result.frame);
            net::sendAll(socket, bytes.data(), bytes.size());
            return;
        }

        request.payload.resize(header.payloadLength);
        if (!net::receiveExact(socket, request.payload.data(),
                               request.payload.size()))
            return;
        const auto result = dispatcher_.dispatch(request, session);
        const auto bytes = protocol::encodeFrame(result.frame);
        net::sendAll(socket, bytes.data(), bytes.size());
        if (result.closeAfterResponse) return;
    }
}

void TcpServer::reapFinishedWorkers() {
    for (auto it = workers_.begin(); it != workers_.end();) {
        bool active;
        {
            std::lock_guard<std::mutex> lock(socketsMutex_);
            active = activeSockets_.count(it->socket) != 0;
        }
        if (active) {
            ++it;
        } else {
            if (it->thread.joinable()) it->thread.join();
            it = workers_.erase(it);
        }
    }
}

void TcpServer::stopAndJoin() noexcept {
    if (listenSocket_ >= 0) {
        net::closeSocket(listenSocket_);
        listenSocket_ = -1;
    }
    {
        std::lock_guard<std::mutex> lock(socketsMutex_);
        for (int socket : activeSockets_) ::shutdown(socket, SHUT_RDWR);
    }
    for (Worker& worker : workers_)
        if (worker.thread.joinable()) worker.thread.join();
    workers_.clear();
}

}  // namespace server
}  // namespace taskctl
