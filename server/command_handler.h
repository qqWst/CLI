#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "../codec/protocol.h"
#include "../src/task_manager.h"

namespace taskctl {
namespace server {

struct SessionState {
    bool helloComplete = false;
    bool authenticated = false;
    unsigned int failedAuthAttempts = 0;
};

struct DispatchResult {
    protocol::Frame frame;
    bool closeAfterResponse = false;
};

class CommandDispatcher {
public:
    CommandDispatcher(TaskManager& manager, bool protectedMode,
                      std::unordered_set<std::string> allowedTokens,
                      std::uint32_t maxPayload);

    DispatchResult dispatch(const protocol::Frame& request,
                            SessionState& session);
    DispatchResult reject(const protocol::Frame& request,
                         protocol::ErrorCode code, const std::string& message,
                         bool closeAfterResponse = false) const;

private:
    DispatchResult dispatchReadyCommand(const protocol::Frame& request,
                                        SessionState& session);
    DispatchResult response(const protocol::Frame& request,
                            const std::vector<std::uint8_t>& payload,
                            bool closeAfterResponse = false) const;
    DispatchResult error(const protocol::Frame& request,
                         protocol::ErrorCode code, const std::string& message,
                         bool closeAfterResponse = false) const;

    TaskManager& manager_;
    bool protectedMode_;
    std::unordered_set<std::string> allowedTokens_;
    std::uint32_t maxPayload_;
    std::mutex coreMutex_;
};

}  // namespace server
}  // namespace taskctl
