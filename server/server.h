#pragma once

#include <atomic>
#include <csignal>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "command_handler.h"

namespace taskctl {
namespace server {

enum class LogLevel {
    ERROR = 0,
    INFO = 1,
    DEBUG = 2
};

struct ServerConfig {
    std::string listenAddress = "127.0.0.1:9000";
    std::string stateFile = "tasks.db";
    bool protectedMode = false;
    std::uint32_t maxPayload = protocol::kDefaultMaxPayload;
    std::uint32_t clientTimeoutMs = 300000;
    LogLevel logLevel = LogLevel::INFO;
};

class TcpServer {
public:
    TcpServer(ServerConfig config,
              std::unordered_set<std::string> allowedTokens = {});
    ~TcpServer();

    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    void run(const volatile std::sig_atomic_t& stopRequested);

private:
    struct Worker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> finished;
    };

    void acceptClient();
    void serveClient(int socketFd);
    void reapFinishedWorkers();
    void stopAndJoin() noexcept;

    ServerConfig config_;
    TaskManager manager_;
    CommandDispatcher dispatcher_;
    int listenSocket_ = -1;
    std::mutex activeSocketsMutex_;
    std::set<int> activeSockets_;
    std::vector<Worker> workers_;
};

}  // namespace server
}  // namespace taskctl
