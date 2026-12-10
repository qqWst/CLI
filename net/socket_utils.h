#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace taskctl {
namespace net {

struct Endpoint {
    std::string host;
    std::uint16_t port = 0;
};

enum class ReadStatus {
    COMPLETE,
    PEER_CLOSED,
    TRUNCATED
};

Endpoint parseEndpoint(const std::string& value, bool allowEmptyHost);
int connectTcp(const std::string& address, std::uint32_t timeoutMs);
int listenTcp(const std::string& address, int backlog = 128);
std::string boundAddress(int socketFd);
void setSocketTimeouts(int socketFd, std::uint32_t timeoutMs);
ReadStatus receiveExact(int socketFd, std::uint8_t* destination,
                        std::size_t length);
void sendAll(int socketFd, const std::uint8_t* bytes, std::size_t length);
void closeSocket(int socketFd) noexcept;
std::string lastSocketError();

}  // namespace net
}  // namespace taskctl
