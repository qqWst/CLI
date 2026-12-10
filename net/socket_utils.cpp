#include "socket_utils.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

namespace taskctl {
namespace net {
namespace {

std::string errorText(const std::string& operation, int errorNumber) {
    std::ostringstream message;
    message << operation << ": " << std::strerror(errorNumber);
    return message.str();
}

void setNonBlocking(int socketFd, bool enabled) {
    const int currentFlags = ::fcntl(socketFd, F_GETFL, 0);
    if (currentFlags < 0) {
        throw std::runtime_error(errorText("fcntl(F_GETFL)", errno));
    }
    const int requestedFlags = enabled ? (currentFlags | O_NONBLOCK)
                                       : (currentFlags & ~O_NONBLOCK);
    if (requestedFlags != currentFlags &&
        ::fcntl(socketFd, F_SETFL, requestedFlags) < 0) {
        throw std::runtime_error(errorText("fcntl(F_SETFL)", errno));
    }
}

int remainingMilliseconds(
    const std::chrono::steady_clock::time_point& deadline) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) return 0;
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
    const auto roundedUp = remaining + std::chrono::milliseconds(1);
    if (roundedUp.count() > 2147483647LL) return 2147483647;
    return static_cast<int>(roundedUp.count());
}

int waitForConnect(int socketFd, std::uint32_t timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() +
                         std::chrono::milliseconds(timeoutMs);
    pollfd descriptor{};
    descriptor.fd = socketFd;
    descriptor.events = POLLOUT;

    while (true) {
        const int waitMs = remainingMilliseconds(deadline);
        if (waitMs == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        const int result = ::poll(&descriptor, 1, waitMs);
        if (result < 0 && errno == EINTR) continue;
        if (result < 0) return -1;
        if (result == 0) {
            errno = ETIMEDOUT;
            return -1;
        }

        int socketError = 0;
        socklen_t errorLength = sizeof(socketError);
        if (::getsockopt(socketFd, SOL_SOCKET, SO_ERROR, &socketError,
                         &errorLength) < 0) {
            return -1;
        }
        if (socketError != 0) {
            errno = socketError;
            return -1;
        }
        return 0;
    }
}

}  // namespace

Endpoint parseEndpoint(const std::string& value, bool allowEmptyHost) {
    if (value.empty()) {
        throw std::invalid_argument("Address must be written as HOST:PORT.");
    }

    std::string host;
    std::string portText;
    if (value.front() == '[') {
        const std::size_t closeBracket = value.find(']');
        if (closeBracket == std::string::npos || closeBracket + 1 >= value.size() ||
            value[closeBracket + 1] != ':') {
            throw std::invalid_argument(
                "IPv6 addresses must use the form [HOST]:PORT.");
        }
        host = value.substr(1, closeBracket - 1);
        portText = value.substr(closeBracket + 2);
    } else {
        const std::size_t colon = value.rfind(':');
        if (colon == std::string::npos || value.find(':') != colon) {
            throw std::invalid_argument(
                "Address must use HOST:PORT (put IPv6 hosts in brackets).");
        }
        host = value.substr(0, colon);
        portText = value.substr(colon + 1);
    }

    if (host.empty() && !allowEmptyHost) {
        throw std::invalid_argument("A server host must not be empty.");
    }
    if (portText.empty()) {
        throw std::invalid_argument("A port number is required.");
    }

    unsigned int port = 0;
    for (char character : portText) {
        if (character < '0' || character > '9') {
            throw std::invalid_argument("Port must be a number from 0 to 65535.");
        }
        port = port * 10U + static_cast<unsigned int>(character - '0');
        if (port > 65535U) {
            throw std::invalid_argument("Port must be a number from 0 to 65535.");
        }
    }
    return Endpoint{host, static_cast<std::uint16_t>(port)};
}

int connectTcp(const std::string& address, std::uint32_t timeoutMs) {
    const Endpoint endpoint = parseEndpoint(address, false);
    if (endpoint.port == 0) {
        throw std::invalid_argument("A client cannot connect to port 0.");
    }

    const std::string service = std::to_string(endpoint.port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* results = nullptr;
    const int lookup = ::getaddrinfo(endpoint.host.c_str(), service.c_str(),
                                     &hints, &results);
    if (lookup != 0) {
        throw std::runtime_error(std::string("Address lookup failed: ") +
                                 ::gai_strerror(lookup));
    }

    int connectedSocket = -1;
    int lastError = ECONNREFUSED;
    for (addrinfo* entry = results; entry != nullptr; entry = entry->ai_next) {
        const int socketFd = ::socket(entry->ai_family, entry->ai_socktype,
                                      entry->ai_protocol);
        if (socketFd < 0) {
            lastError = errno;
            continue;
        }

        try {
            setNonBlocking(socketFd, true);
        } catch (...) {
            lastError = errno;
            closeSocket(socketFd);
            continue;
        }

        const int connectResult =
            ::connect(socketFd, entry->ai_addr, entry->ai_addrlen);
        if (connectResult == 0 ||
            (errno == EINPROGRESS && waitForConnect(socketFd, timeoutMs) == 0)) {
            try {
                setNonBlocking(socketFd, false);
                setSocketTimeouts(socketFd, timeoutMs);
                connectedSocket = socketFd;
                break;
            } catch (...) {
                lastError = errno;
                closeSocket(socketFd);
                continue;
            }
        }

        lastError = errno;
        closeSocket(socketFd);
    }

    ::freeaddrinfo(results);
    if (connectedSocket < 0) {
        throw std::runtime_error(errorText("Could not connect to " + address,
                                           lastError));
    }
    return connectedSocket;
}

int listenTcp(const std::string& address, int backlog) {
    const Endpoint endpoint = parseEndpoint(address, true);
    const std::string service = std::to_string(endpoint.port);
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    hints.ai_flags = AI_PASSIVE;

    const char* host = endpoint.host.empty() || endpoint.host == "*"
                           ? nullptr
                           : endpoint.host.c_str();
    addrinfo* results = nullptr;
    const int lookup = ::getaddrinfo(host, service.c_str(), &hints, &results);
    if (lookup != 0) {
        throw std::runtime_error(std::string("Listen address lookup failed: ") +
                                 ::gai_strerror(lookup));
    }

    int listeningSocket = -1;
    int lastError = EADDRNOTAVAIL;
    for (addrinfo* entry = results; entry != nullptr; entry = entry->ai_next) {
        const int socketFd = ::socket(entry->ai_family, entry->ai_socktype,
                                      entry->ai_protocol);
        if (socketFd < 0) {
            lastError = errno;
            continue;
        }

        int reuseAddress = 1;
        (void)::setsockopt(socketFd, SOL_SOCKET, SO_REUSEADDR, &reuseAddress,
                           sizeof(reuseAddress));
        if (::bind(socketFd, entry->ai_addr, entry->ai_addrlen) == 0 &&
            ::listen(socketFd, backlog) == 0) {
            listeningSocket = socketFd;
            break;
        }

        lastError = errno;
        closeSocket(socketFd);
    }

    ::freeaddrinfo(results);
    if (listeningSocket < 0) {
        throw std::runtime_error(errorText("Could not listen on " + address,
                                           lastError));
    }
    return listeningSocket;
}

std::string boundAddress(int socketFd) {
    sockaddr_storage address{};
    socklen_t length = sizeof(address);
    if (::getsockname(socketFd, reinterpret_cast<sockaddr*>(&address), &length) <
        0) {
        throw std::runtime_error(errorText("getsockname", errno));
    }

    char host[NI_MAXHOST]{};
    char service[NI_MAXSERV]{};
    const int result = ::getnameinfo(
        reinterpret_cast<sockaddr*>(&address), length, host, sizeof(host),
        service, sizeof(service), NI_NUMERICHOST | NI_NUMERICSERV);
    if (result != 0) {
        throw std::runtime_error(std::string("Could not format listen address: ") +
                                 ::gai_strerror(result));
    }

    if (address.ss_family == AF_INET6) {
        return std::string("[") + host + "]:" + service;
    }
    return std::string(host) + ":" + service;
}

void setSocketTimeouts(int socketFd, std::uint32_t timeoutMs) {
    timeval timeout{};
    timeout.tv_sec = static_cast<time_t>(timeoutMs / 1000U);
    timeout.tv_usec = static_cast<suseconds_t>((timeoutMs % 1000U) * 1000U);
    if (::setsockopt(socketFd, SOL_SOCKET, SO_RCVTIMEO, &timeout,
                     sizeof(timeout)) < 0) {
        throw std::runtime_error(errorText("setsockopt(SO_RCVTIMEO)", errno));
    }
    if (::setsockopt(socketFd, SOL_SOCKET, SO_SNDTIMEO, &timeout,
                     sizeof(timeout)) < 0) {
        throw std::runtime_error(errorText("setsockopt(SO_SNDTIMEO)", errno));
    }
}

ReadStatus receiveExact(int socketFd, std::uint8_t* destination,
                        std::size_t length) {
    std::size_t received = 0;
    while (received < length) {
        const ssize_t count = ::recv(socketFd, destination + received,
                                     length - received, 0);
        if (count == 0) {
            return received == 0 ? ReadStatus::PEER_CLOSED
                                 : ReadStatus::TRUNCATED;
        }
        if (count < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error(errorText("recv", errno));
        }
        received += static_cast<std::size_t>(count);
    }
    return ReadStatus::COMPLETE;
}

void sendAll(int socketFd, const std::uint8_t* bytes, std::size_t length) {
    std::size_t sent = 0;
    while (sent < length) {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        const ssize_t count = ::send(socketFd, bytes + sent, length - sent,
                                     flags);
        if (count < 0) {
            if (errno == EINTR) continue;
            throw std::runtime_error(errorText("send", errno));
        }
        if (count == 0) {
            throw std::runtime_error("send returned zero before the frame was sent.");
        }
        sent += static_cast<std::size_t>(count);
    }
}

void closeSocket(int socketFd) noexcept {
    if (socketFd >= 0) (void)::close(socketFd);
}

std::string lastSocketError() {
    return std::strerror(errno);
}

}  // namespace net
}  // namespace taskctl
