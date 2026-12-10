#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "../codec/protocol.h"

namespace taskctl {
namespace client {

class RemoteError : public std::runtime_error {
public:
    RemoteError(protocol::ErrorCode code, const std::string& message);
    protocol::ErrorCode code() const noexcept;

private:
    protocol::ErrorCode code_;
};

class ClientConnection {
public:
    ClientConnection(const std::string& address, std::uint32_t timeoutMs,
                     std::uint32_t maxPayload, const std::string& token,
                     bool debug = false);
    ~ClientConnection();

    ClientConnection(const ClientConnection&) = delete;
    ClientConnection& operator=(const ClientConnection&) = delete;

    std::vector<std::uint8_t> call(protocol::Command command,
                                   const std::vector<std::uint8_t>& payload = {});
    void close() noexcept;

private:
    protocol::Frame exchange(protocol::Command command,
                             const std::vector<std::uint8_t>& payload);
    protocol::Frame receiveFrame();

    int socketFd_ = -1;
    std::uint32_t maxPayload_;
    std::uint64_t nextRequestId_ = 1;
    bool debug_ = false;
};

}  // namespace client
}  // namespace taskctl
