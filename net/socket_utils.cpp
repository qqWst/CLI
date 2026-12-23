#include "socket_utils.h"

#include <cerrno>
#include <climits>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <utility>

namespace taskctl {
namespace net {
namespace {

std::pair<std::string, std::string> splitAddress(const std::string& address,
                                                bool server) {
    std::string host;
    std::string port;

    if (!address.empty() && address[0] == '[') {
        const std::size_t end = address.find(']');
        if (end == std::string::npos || end + 1 >= address.size() ||
            address[end + 1] != ':')
            throw std::invalid_argument("Use [IPv6]:PORT for an IPv6 address.");
        host = address.substr(1, end - 1);
        port = address.substr(end + 2);
    } else {
        const std::size_t colon = address.rfind(':');
        if (colon == std::string::npos || address.find(':') != colon)
            throw std::invalid_argument("Address must be HOST:PORT.");
        host = address.substr(0, colon);
        port = address.substr(colon + 1);
    }

    if ((host.empty() || host == "*") && !server)
        throw std::invalid_argument("Server host must not be empty or '*'.");
    if (port.empty()) throw std::invalid_argument("Port is required.");
    for (char c : port) {
        if (c < '0' || c > '9')
            throw std::invalid_argument("Port must be a number from 0 to 65535.");
    }
    const unsigned long value = std::stoul(port);
    if (value > 65535 || (!server && value == 0))
        throw std::invalid_argument("Port must be a number from 1 to 65535.");
    return {host, port};
}

void setNonBlocking(int fd, bool enabled) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) throw std::runtime_error("fcntl failed: " + lastSocketError());
    const int newFlags = enabled ? flags | O_NONBLOCK : flags & ~O_NONBLOCK;
    if (::fcntl(fd, F_SETFL, newFlags) < 0)
        throw std::runtime_error("fcntl failed: " + lastSocketError());
}

bool waitForConnect(int fd, std::uint32_t timeoutMs) {
    pollfd event{};
    event.fd = fd;
    event.events = POLLOUT;
    const int timeout = timeoutMs > static_cast<std::uint32_t>(INT_MAX)
                            ? INT_MAX
                            : static_cast<int>(timeoutMs);
    int result;
    do {
        result = ::poll(&event, 1, timeout);
    } while (result < 0 && errno == EINTR);
    if (result == 0) errno = ETIMEDOUT;
    if (result <= 0) return false;

    int error = 0;
    socklen_t size = sizeof(error);
    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) < 0) return false;
    if (error != 0) errno = error;
    return error == 0;
}

addrinfo* resolve(const std::string& host, const std::string& port,
                  bool passive) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = passive ? AI_PASSIVE : 0;
    addrinfo* result = nullptr;
    const char* hostName = host.empty() || host == "*" ? nullptr : host.c_str();
    const int status = ::getaddrinfo(hostName, port.c_str(), &hints, &result);
    if (status != 0)
        throw std::runtime_error(std::string("Address lookup failed: ") +
                                 ::gai_strerror(status));
    return result;
}

}  // namespace

int connectTcp(const std::string& address, std::uint32_t timeoutMs) {
    const auto parts = splitAddress(address, false);
    addrinfo* addresses = resolve(parts.first, parts.second, false);
    int connected = -1;

    for (addrinfo* item = addresses; item; item = item->ai_next) {
        const int fd = ::socket(item->ai_family, item->ai_socktype, item->ai_protocol);
        if (fd < 0) continue;
        try {
            setNonBlocking(fd, true);
            int result = ::connect(fd, item->ai_addr, item->ai_addrlen);
            if (result == 0 || (errno == EINPROGRESS && waitForConnect(fd, timeoutMs))) {
                setNonBlocking(fd, false);
                setSocketTimeouts(fd, timeoutMs);
                connected = fd;
                break;
            }
        } catch (...) {
            closeSocket(fd);
            ::freeaddrinfo(addresses);
            throw;
        }
        closeSocket(fd);
    }

    ::freeaddrinfo(addresses);
    if (connected < 0)
        throw std::runtime_error("Could not connect to " + address + ": " +
                                 lastSocketError());
    return connected;
}

int listenTcp(const std::string& address) {
    const auto parts = splitAddress(address, true);
    addrinfo* addresses = resolve(parts.first, parts.second, true);
    int listener = -1;

    for (addrinfo* item = addresses; item; item = item->ai_next) {
        const int fd = ::socket(item->ai_family, item->ai_socktype, item->ai_protocol);
        if (fd < 0) continue;
        int reuse = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        if (::bind(fd, item->ai_addr, item->ai_addrlen) == 0 &&
            ::listen(fd, 128) == 0) {
            listener = fd;
            break;
        }
        closeSocket(fd);
    }

    ::freeaddrinfo(addresses);
    if (listener < 0)
        throw std::runtime_error("Could not listen on " + address + ": " +
                                 lastSocketError());
    return listener;
}

void setSocketTimeouts(int fd, std::uint32_t timeoutMs) {
    timeval timeout{};
    timeout.tv_sec = timeoutMs / 1000;
    timeout.tv_usec = (timeoutMs % 1000) * 1000;
    if (::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0)
        throw std::runtime_error("Could not set socket timeout: " + lastSocketError());
}

bool receiveExact(int fd, std::uint8_t* data, std::size_t size) {
    std::size_t received = 0;
    while (received < size) {
        const ssize_t count = ::recv(fd, data + received, size - received, 0);
        if (count == 0) return false;
        if (count < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error("recv failed: " + lastSocketError());
        }
        received += static_cast<std::size_t>(count);
    }
    return true;
}

void sendAll(int fd, const std::uint8_t* data, std::size_t size) {
    std::size_t sent = 0;
    while (sent < size) {
#ifdef MSG_NOSIGNAL
        const ssize_t count = ::send(fd, data + sent, size - sent, MSG_NOSIGNAL);
#else
        const ssize_t count = ::send(fd, data + sent, size - sent, 0);
#endif
        if (count < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error("send failed: " + lastSocketError());
        }
        if (count == 0) throw std::runtime_error("send returned zero.");
        sent += static_cast<std::size_t>(count);
    }
}

void closeSocket(int fd) noexcept {
    if (fd >= 0) ::close(fd);
}

std::string lastSocketError() {
    return std::strerror(errno);
}

}  // namespace net
}  // namespace taskctl
