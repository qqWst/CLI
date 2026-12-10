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

void logMessage(LogLevel configured, LogLevel messageLevel,
                const std::string& message) {
    if (static_cast<int>(messageLevel) > static_cast<int>(configured)) return;
    const char* name = messageLevel == LogLevel::ERROR
                           ? "ERROR"
                           : (messageLevel == LogLevel::DEBUG ? "DEBUG" : "INFO");
    std::cerr << '[' << name << "] " << message << '\n';
}

}  // namespace

TcpServer::TcpServer(ServerConfig config,
                     std::unordered_set<std::string> allowedTokens)
    : config_(std::move(config)), manager_(config_.stateFile),
      dispatcher_(manager_, config_.protectedMode, std::move(allowedTokens),
                  config_.maxPayload) {}

TcpServer::~TcpServer() {
    stopAndJoin();
}

void TcpServer::run(const volatile std::sig_atomic_t& stopRequested) {
    listenSocket_ = net::listenTcp(config_.listenAddress);
    std::cout << "LISTENING " << net::boundAddress(listenSocket_) << std::endl;

    try {
        while (stopRequested == 0) {
            pollfd descriptor{};
            descriptor.fd = listenSocket_;
            descriptor.events = POLLIN;

            const int ready = ::poll(&descriptor, 1, 250);
            if (ready < 0) {
                if (errno == EINTR) continue;
                throw std::runtime_error("poll failed: " + net::lastSocketError());
            }
            if (ready > 0) {
                if ((descriptor.revents & POLLIN) != 0) acceptClient();
                if ((descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
                    throw std::runtime_error("Listen socket reported an error.");
                }
            }
            reapFinishedWorkers();
        }
    } catch (...) {
        stopAndJoin();
        throw;
    }

    stopAndJoin();
    std::cout << "Server stopped." << std::endl;
}

void TcpServer::acceptClient() {
    sockaddr_storage address{};
    socklen_t addressLength = sizeof(address);
    const int clientSocket = ::accept(
        listenSocket_, reinterpret_cast<sockaddr*>(&address), &addressLength);
    if (clientSocket < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return;
        logMessage(config_.logLevel, LogLevel::ERROR,
                   "Could not accept a client: " + net::lastSocketError());
        return;
    }

    try {
        net::setSocketTimeouts(clientSocket, config_.clientTimeoutMs);
    } catch (const std::exception& exception) {
        logMessage(config_.logLevel, LogLevel::ERROR,
                   std::string("Could not set client timeout: ") + exception.what());
        net::closeSocket(clientSocket);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(activeSocketsMutex_);
        activeSockets_.insert(clientSocket);
    }

    const auto finished = std::make_shared<std::atomic<bool>>(false);
    try {
        workers_.push_back(Worker{std::thread(), finished});
        try {
            workers_.back().thread = std::thread([this, clientSocket, finished]() {
                try {
                    serveClient(clientSocket);
                } catch (const std::exception& exception) {
                    logMessage(config_.logLevel, LogLevel::DEBUG,
                               std::string("Client connection ended: ") +
                                   exception.what());
                } catch (...) {
                    logMessage(config_.logLevel, LogLevel::DEBUG,
                               "Client connection ended after an unknown error.");
                }

                {
                    std::lock_guard<std::mutex> lock(activeSocketsMutex_);
                    activeSockets_.erase(clientSocket);
                }
                (void)::shutdown(clientSocket, SHUT_RDWR);
                net::closeSocket(clientSocket);
                finished->store(true, std::memory_order_release);
            });
        } catch (...) {
            workers_.pop_back();
            throw;
        }
    } catch (const std::exception& exception) {
        {
            std::lock_guard<std::mutex> lock(activeSocketsMutex_);
            activeSockets_.erase(clientSocket);
        }
        net::closeSocket(clientSocket);
        logMessage(config_.logLevel, LogLevel::ERROR,
                   std::string("Could not start a client worker: ") +
                       exception.what());
    }
}

void TcpServer::serveClient(int socketFd) {
    SessionState session;
    while (true) {
        std::array<std::uint8_t, protocol::kHeaderSize> headerBytes{};
        const net::ReadStatus headerStatus =
            net::receiveExact(socketFd, headerBytes.data(), headerBytes.size());
        if (headerStatus != net::ReadStatus::COMPLETE) return;

        protocol::Header header;
        try {
            header = protocol::decodeHeader(headerBytes.data(), headerBytes.size());
        } catch (const protocol::ProtocolError&) {
            // With an invalid magic value we cannot trust the header fields
            // enough to formulate a corresponding error response.
            return;
        }

        protocol::Frame request;
        request.version = header.version;
        request.messageType = header.messageType;
        request.command = header.command;
        request.requestId = header.requestId;

        if (header.payloadLength > config_.maxPayload) {
            const DispatchResult result = dispatcher_.reject(
                request, protocol::ErrorCode::MESSAGE_TOO_LARGE,
                "Frame payload exceeds the configured limit.", true);
            const std::vector<std::uint8_t> encoded =
                protocol::encodeFrame(result.frame);
            net::sendAll(socketFd, encoded.data(), encoded.size());
            return;
        }

        // The announced length is checked against the configured limit before
        // allocating the payload buffer. receiveExact consumes only this frame;
        // any later frames remain in the TCP receive queue for the next loop.
        request.payload.resize(header.payloadLength);
        const net::ReadStatus payloadStatus = net::receiveExact(
            socketFd, request.payload.data(), request.payload.size());
        if (payloadStatus != net::ReadStatus::COMPLETE) return;

        const DispatchResult result = dispatcher_.dispatch(request, session);
        const std::vector<std::uint8_t> encoded =
            protocol::encodeFrame(result.frame);
        net::sendAll(socketFd, encoded.data(), encoded.size());
        if (result.closeAfterResponse) return;
    }
}

void TcpServer::reapFinishedWorkers() {
    auto worker = workers_.begin();
    while (worker != workers_.end()) {
        if (worker->finished->load(std::memory_order_acquire)) {
            if (worker->thread.joinable()) worker->thread.join();
            worker = workers_.erase(worker);
        } else {
            ++worker;
        }
    }
}

void TcpServer::stopAndJoin() noexcept {
    if (listenSocket_ >= 0) {
        (void)::shutdown(listenSocket_, SHUT_RDWR);
        net::closeSocket(listenSocket_);
        listenSocket_ = -1;
    }

    {
        std::lock_guard<std::mutex> lock(activeSocketsMutex_);
        for (int socketFd : activeSockets_) {
            (void)::shutdown(socketFd, SHUT_RDWR);
        }
    }

    for (Worker& worker : workers_) {
        if (worker.thread.joinable()) worker.thread.join();
    }
    workers_.clear();
}

}  // namespace server
}  // namespace taskctl
