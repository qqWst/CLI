#include "client.h"

#include "../net/socket_utils.h"

#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <sys/socket.h>
#include <utility>

namespace taskctl {
namespace client {

ClientConnection::ClientConnection(const std::string& address,
                                   std::uint32_t timeoutMs,
                                   std::uint32_t maxPayload,
                                   const std::string& token, bool debug)
    : maxPayload_(maxPayload), debug_(debug) {
    if (maxPayload_ < 4) throw std::invalid_argument("Payload limit is too small.");
    socketFd_ = net::connectTcp(address, timeoutMs);
    try {
        const auto hello = exchange(
            protocol::Command::HELLO,
            protocol::encodeVersionPayload(protocol::kProtocolVersion));
        if (protocol::decodeVersionPayload(hello.payload) !=
            protocol::kProtocolVersion)
            throw std::runtime_error("Server accepted an unexpected version.");
        if (!token.empty()) {
            const auto auth = exchange(
                protocol::Command::AUTH, protocol::encodeAuthPayload(token));
            if (!auth.payload.empty())
                throw protocol::ProtocolError(protocol::ErrorCode::INVALID_FRAME,
                                              "AUTH response must be empty.");
        }
    } catch (...) {
        close();
        throw;
    }
}

ClientConnection::~ClientConnection() { close(); }

std::vector<std::uint8_t> ClientConnection::call(
    protocol::Command command, const std::vector<std::uint8_t>& payload) {
    auto reply = exchange(command, payload);
    if ((command == protocol::Command::PING ||
         command == protocol::Command::QUIT) && !reply.payload.empty())
        throw protocol::ProtocolError(protocol::ErrorCode::INVALID_FRAME,
                                      "Expected an empty response.");
    if (command == protocol::Command::QUIT) close();
    return std::move(reply.payload);
}

protocol::Frame ClientConnection::exchange(
    protocol::Command command, const std::vector<std::uint8_t>& payload) {
    if (socketFd_ < 0) throw std::runtime_error("Connection is closed.");
    if (payload.size() > maxPayload_)
        throw protocol::ProtocolError(protocol::ErrorCode::MESSAGE_TOO_LARGE,
                                      "Request is larger than the client limit.");
    if (nextRequestId_ == 0)
        throw std::runtime_error("Request ID space is exhausted.");

    protocol::Frame request;
    request.messageType = static_cast<std::uint8_t>(protocol::MessageType::REQUEST);
    request.command = static_cast<std::uint16_t>(command);
    request.requestId = nextRequestId_++;
    request.payload = payload;

    if (debug_)
        std::cerr << "send command=" << request.command
                  << " request_id=" << request.requestId
                  << " payload_bytes=" << payload.size()
                  << (command == protocol::Command::AUTH ? " <redacted>" : "")
                  << '\n';

    const auto bytes = protocol::encodeFrame(request);
    net::sendAll(socketFd_, bytes.data(), bytes.size());
    auto reply = receiveFrame();
    if (reply.requestId != request.requestId || reply.command != request.command)
        throw protocol::ProtocolError(protocol::ErrorCode::INVALID_FRAME,
                                      "Response does not match request.");

    if (debug_)
        std::cerr << "recv request_id=" << reply.requestId
                  << " payload_bytes=" << reply.payload.size() << '\n';

    if (reply.messageType == static_cast<std::uint8_t>(protocol::MessageType::ERROR)) {
        const auto error = protocol::decodeErrorPayload(reply.payload);
        throw std::runtime_error(protocol::errorCodeName(error.code) + ": " +
                                 error.message);
    }
    if (reply.messageType != static_cast<std::uint8_t>(protocol::MessageType::RESPONSE))
        throw protocol::ProtocolError(protocol::ErrorCode::INVALID_FRAME,
                                      "Expected RESPONSE or ERROR.");
    return reply;
}

protocol::Frame ClientConnection::receiveFrame() {
    std::array<std::uint8_t, protocol::kHeaderSize> header{};
    if (!net::receiveExact(socketFd_, header.data(), header.size()))
        throw std::runtime_error("Server closed the connection.");

    const auto fields = protocol::decodeHeader(header.data(), header.size());
    if (fields.payloadLength > maxPayload_ ||
        fields.payloadLength > std::numeric_limits<std::size_t>::max() -
                                   protocol::kHeaderSize)
        throw protocol::ProtocolError(protocol::ErrorCode::MESSAGE_TOO_LARGE,
                                      "Server response is too large.");

    std::vector<std::uint8_t> bytes(header.begin(), header.end());
    bytes.resize(protocol::kHeaderSize + fields.payloadLength);
    if (fields.payloadLength &&
        !net::receiveExact(socketFd_, bytes.data() + protocol::kHeaderSize,
                           fields.payloadLength))
        throw std::runtime_error("Server closed in the middle of a frame.");
    return protocol::decodeFrame(bytes, maxPayload_);
}

void ClientConnection::close() noexcept {
    if (socketFd_ >= 0) {
        ::shutdown(socketFd_, SHUT_RDWR);
        net::closeSocket(socketFd_);
        socketFd_ = -1;
    }
}

}  // namespace client
}  // namespace taskctl
