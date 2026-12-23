#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace taskctl {
namespace net {

int connectTcp(const std::string& address, std::uint32_t timeoutMs);
int listenTcp(const std::string& address);
void setSocketTimeouts(int socketFd, std::uint32_t timeoutMs);
bool receiveExact(int socketFd, std::uint8_t* data, std::size_t size);
void sendAll(int socketFd, const std::uint8_t* data, std::size_t size);
void closeSocket(int socketFd) noexcept;
std::string lastSocketError();

}  // namespace net
}  // namespace taskctl
