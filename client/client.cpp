#include "client.h"

#include "../net/socket_utils.h"

#include <array>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <sys/socket.h>
#include <utility>

namespace taskctl {
namespace client {
namespace {

std::string remoteErrorMessage(protocol::ErrorCode code,
                               const std::string& message) {
    std::ostringstream output;
    output << protocol::errorCodeName(code) << " ("
           << static_cast<unsigned int>(code) << "): " << message;
    return output.str();
}

const char* commandName(protocol::Command command) {
    switch (command) {
        case protocol::Command::HELLO: return "HELLO";
        case protocol::Command::AUTH: return "AUTH";
        case protocol::Command::PING: return "PING";
        case protocol::Command::QUIT: return "QUIT";
        case protocol::Command::CREATE: return "CREATE";
        case protocol::Command::GET: return "GET";
        case protocol::Command::LIST: return "LIST";
        case protocol::Command::START_NEXT: return "START_NEXT";
        case protocol::Command::COMPLETE: return "COMPLETE";
        case protocol::Command::FAIL: return "FAIL";
        case protocol::Command::CANCEL: return "CANCEL";
        case protocol::Command::STATS: return "STATS";
    }
    return "UNKNOWN";
}

std::string frameReadError(net::ReadStatus status) {
    if (status == net::ReadStatus::PEER_CLOSED) {
        return "Server closed the connection before replying.";
    }
    if (status == net::ReadStatus::TRUNCATED) {
        return "Server closed the connection in the middle of a frame.";
    }
    return "Could not read a server frame.";
}

}  // namespace

RemoteError::RemoteError(protocol::ErrorCode code, const std::string& message)
    : std::runtime_error(remoteErrorMessage(code, message)), code_(code) {}

protocol::ErrorCode RemoteError::code() const noexcept {
    return code_;
}

ClientConnection::ClientConnection(const std::string& address,
                                   std::uint32_t timeoutMs,
                                   std::uint32_t maxPayload,
                                   const std::string& token, bool debug)
    : maxPayload_(maxPayload), debug_(debug) {
    if (maxPayload_ < 4U) {
        throw std::invalid_argument("Maximum payload must be at least 4 bytes.");
    }

    socketFd_ = net::connectTcp(address, timeoutMs);
    try {
        protocol::Frame hello = exchange(
            protocol::Command::HELLO,
            protocol::encodeVersionPayload(protocol::kProtocolVersion));
        const std::uint8_t acceptedVersion =
            protocol::decodeVersionPayload(hello.payload);
        if (acceptedVersion != protocol::kProtocolVersion) {
            throw std::runtime_error(
                "Server accepted an unexpected protocol version.");
        }

        if (!token.empty()) {
            const protocol::Frame auth = exchange(
                protocol::Command::AUTH, protocol::encodeAuthPayload(token));
            if (!auth.payload.empty()) {
                throw protocol::ProtocolError(
                    protocol::ErrorCode::INVALID_FRAME,
                    "AUTH success response must have an empty payload.");
            }
        }
    } catch (...) {
        close();
        throw;
    }
}

ClientConnection::~ClientConnection() {
    close();
}

std::vector<std::uint8_t> ClientConnection::call(
    protocol::Command command, const std::vector<std::uint8_t>& payload) {
    protocol::Frame response = exchange(command, payload);
    if ((command == protocol::Command::PING ||
         command == protocol::Command::QUIT) && !response.payload.empty()) {
        throw protocol::ProtocolError(
            protocol::ErrorCode::INVALID_FRAME,
            "This command must have an empty success payload.");
    }
    if (command == protocol::Command::QUIT) close();
    return std::move(response.payload);
}

protocol::Frame ClientConnection::exchange(
    protocol::Command command, const std::vector<std::uint8_t>& payload) {
    if (socketFd_ < 0) {
        throw std::runtime_error("The client connection is already closed.");
    }
    if (payload.size() > maxPayload_) {
        throw protocol::ProtocolError(
            protocol::ErrorCode::MESSAGE_TOO_LARGE,
            "Request payload exceeds the configured client limit.");
    }
    if (nextRequestId_ == 0) {
        throw std::runtime_error("Request ID space is exhausted.");
    }

    protocol::Frame request;
    request.version = protocol::kProtocolVersion;
    request.messageType =
        static_cast<std::uint8_t>(protocol::MessageType::REQUEST);
    request.command = static_cast<std::uint16_t>(command);
    request.requestId = nextRequestId_;
    request.payload = payload;
    if (nextRequestId_ == std::numeric_limits<std::uint64_t>::max()) {
        nextRequestId_ = 0;
    } else {
        ++nextRequestId_;
    }

    if (debug_) {
        std::cerr << "send " << commandName(command) << " request_id="
                  << request.requestId << " payload_bytes=" << payload.size();
        if (command == protocol::Command::AUTH) std::cerr << " payload=<redacted>";
        std::cerr << '\n';
    }

    const std::vector<std::uint8_t> encoded = protocol::encodeFrame(request);
    net::sendAll(socketFd_, encoded.data(), encoded.size());
    protocol::Frame response = receiveFrame();
    if (response.requestId != request.requestId ||
        response.command != request.command) {
        throw protocol::ProtocolError(
            protocol::ErrorCode::INVALID_FRAME,
            "Server response does not match the outstanding request.");
    }

    if (debug_) {
        std::cerr << "recv "
                  << (response.messageType ==
                              static_cast<std::uint8_t>(protocol::MessageType::ERROR)
                          ? "ERROR"
                          : "RESPONSE")
                  << " request_id=" << response.requestId
                  << " payload_bytes=" << response.payload.size() << '\n';
    }

    if (response.messageType ==
        static_cast<std::uint8_t>(protocol::MessageType::ERROR)) {
        const protocol::ErrorPayload error =
            protocol::decodeErrorPayload(response.payload);
        throw RemoteError(error.code, error.message);
    }
    if (response.messageType !=
        static_cast<std::uint8_t>(protocol::MessageType::RESPONSE)) {
        throw protocol::ProtocolError(protocol::ErrorCode::INVALID_FRAME,
                                      "Server returned a non-response message.");
    }
    return response;
}

protocol::Frame ClientConnection::receiveFrame() {
    std::array<std::uint8_t, protocol::kHeaderSize> headerBytes{};
    const net::ReadStatus headerStatus = net::receiveExact(
        socketFd_, headerBytes.data(), headerBytes.size());
    if (headerStatus != net::ReadStatus::COMPLETE) {
        throw std::runtime_error(frameReadError(headerStatus));
    }

    const protocol::Header header =
        protocol::decodeHeader(headerBytes.data(), headerBytes.size());
    if (header.payloadLength > maxPayload_) {
        throw protocol::ProtocolError(
            protocol::ErrorCode::MESSAGE_TOO_LARGE,
            "Server response exceeds the configured client limit.");
    }
    if (header.payloadLength >
        std::numeric_limits<std::size_t>::max() - protocol::kHeaderSize) {
        throw protocol::ProtocolError(protocol::ErrorCode::MESSAGE_TOO_LARGE,
                                      "Server response length overflows memory size.");
    }

    const std::size_t frameSize =
        protocol::kHeaderSize + static_cast<std::size_t>(header.payloadLength);
    std::vector<std::uint8_t> encoded(frameSize);
    for (std::size_t i = 0; i < headerBytes.size(); ++i) {
        encoded[i] = headerBytes[i];
    }
    if (header.payloadLength > 0) {
        const net::ReadStatus payloadStatus = net::receiveExact(
            socketFd_, encoded.data() + protocol::kHeaderSize,
            header.payloadLength);
        if (payloadStatus != net::ReadStatus::COMPLETE) {
            throw std::runtime_error(frameReadError(payloadStatus));
        }
    }
    return protocol::decodeFrame(encoded, maxPayload_);
}

void ClientConnection::close() noexcept {
    if (socketFd_ >= 0) {
        (void)::shutdown(socketFd_, SHUT_RDWR);
        net::closeSocket(socketFd_);
        socketFd_ = -1;
    }
}

}  // namespace client
}  // namespace taskctl
