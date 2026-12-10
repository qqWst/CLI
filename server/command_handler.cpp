#include "command_handler.h"

#include <algorithm>
#include <charconv>
#include <ctime>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace taskctl {
namespace server {
namespace {

using protocol::Command;
using protocol::ErrorCode;
using protocol::Frame;
using protocol::ProtocolError;
using protocol::Reader;
using protocol::TaskRecord;
using protocol::Writer;

bool isKnownCommand(std::uint16_t value) {
    switch (static_cast<Command>(value)) {
        case Command::HELLO:
        case Command::AUTH:
        case Command::PING:
        case Command::QUIT:
        case Command::CREATE:
        case Command::GET:
        case Command::LIST:
        case Command::START_NEXT:
        case Command::COMPLETE:
        case Command::FAIL:
        case Command::CANCEL:
        case Command::STATS:
            return true;
    }
    return false;
}

size_t parseTaskId(const std::string& text) {
    if (text.empty()) {
        throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                            "Task ID must be a positive decimal number.");
    }

    unsigned long long value = 0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end || value == 0 ||
        value > std::numeric_limits<size_t>::max()) {
        throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                            "Task ID must be a positive decimal number.");
    }
    return static_cast<size_t>(value);
}

TaskStatus parseStatus(std::uint8_t value) {
    switch (value) {
        case 1: return TaskStatus::QUEUED;
        case 2: return TaskStatus::RUNNING;
        case 3: return TaskStatus::COMPLETED;
        case 4: return TaskStatus::FAILED;
        case 5: return TaskStatus::CANCELLED;
        default:
            throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                "Unknown task status code.");
    }
}

std::uint8_t statusCode(TaskStatus status) {
    switch (status) {
        case TaskStatus::QUEUED: return 1;
        case TaskStatus::RUNNING: return 2;
        case TaskStatus::COMPLETED: return 3;
        case TaskStatus::FAILED: return 4;
        case TaskStatus::CANCELLED: return 5;
    }
    throw ProtocolError(ErrorCode::INTERNAL_ERROR, "Unknown core task status.");
}

std::uint64_t unixMilliseconds(std::time_t seconds) {
    if (seconds < 0) {
        throw ProtocolError(ErrorCode::INTERNAL_ERROR,
                            "Task timestamp predates the Unix epoch.");
    }
    const auto value = static_cast<std::uint64_t>(seconds);
    if (value > std::numeric_limits<std::uint64_t>::max() / 1000U) {
        throw ProtocolError(ErrorCode::INTERNAL_ERROR,
                            "Task timestamp is outside the protocol range.");
    }
    return value * 1000U;
}

TaskRecord toProtocolRecord(const Task& task, std::uint32_t maxPayload) {
    const int priority = task.getPriority();
    if (priority < 0 || priority > 100) {
        throw ProtocolError(ErrorCode::INTERNAL_ERROR,
                            "Stored task priority is outside the network range.");
    }

    const std::string id = std::to_string(task.getId());
    const std::string& type = task.getTypeName();
    const std::string& payload = task.getPayload();
    const std::string& error = task.getErrorMessage();
    if (type.size() > std::numeric_limits<std::uint16_t>::max() ||
        error.size() > std::numeric_limits<std::uint16_t>::max() ||
        payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw ProtocolError(ErrorCode::MESSAGE_TOO_LARGE,
                            "Task fields exceed the protocol string limits.");
    }

    std::size_t encodedSize = 0;
    const auto addField = [&](std::size_t prefixSize, std::size_t valueSize) {
        if (encodedSize > maxPayload || prefixSize > maxPayload - encodedSize ||
            valueSize > maxPayload - encodedSize - prefixSize) {
            throw ProtocolError(ErrorCode::MESSAGE_TOO_LARGE,
                                "Task record exceeds the configured payload limit.");
        }
        encodedSize += prefixSize + valueSize;
    };
    addField(2, id.size());
    addField(2, type.size());
    addField(4, payload.size());
    addField(1, 0);  // priority
    addField(1, 0);  // status
    addField(8, 0);  // created_at
    addField(8, 0);  // updated_at
    addField(2, error.size());

    TaskRecord record;
    record.id = id;
    record.type = type;
    record.payload = payload;
    record.priority = static_cast<std::uint8_t>(priority);
    record.status = statusCode(task.getStatus());
    record.createdAtMs = unixMilliseconds(task.getCreatedAt());
    record.updatedAtMs = unixMilliseconds(task.getUpdatedAt());
    record.error = error;
    return record;
}

std::vector<std::uint8_t> encodeRecord(const Task& task,
                                      std::uint32_t maxPayload) {
    return protocol::encodeTaskRecord(toProtocolRecord(task, maxPayload));
}

std::string truncateUtf8(const std::string& message, std::size_t maximumBytes) {
    if (message.size() <= maximumBytes) return message;
    std::string shortened = message.substr(0, maximumBytes);
    while (!shortened.empty() && !protocol::isValidUtf8(shortened)) {
        shortened.pop_back();
    }
    return shortened;
}

}  // namespace

CommandDispatcher::CommandDispatcher(
    TaskManager& manager, bool protectedMode,
    std::unordered_set<std::string> allowedTokens, std::uint32_t maxPayload)
    : manager_(manager), protectedMode_(protectedMode),
      allowedTokens_(std::move(allowedTokens)), maxPayload_(maxPayload) {
    if (maxPayload_ < 4U) {
        throw std::invalid_argument(
            "The maximum payload must be at least 4 bytes for protocol errors.");
    }
    if (protectedMode_ && allowedTokens_.empty()) {
        throw std::invalid_argument(
            "Protected mode requires at least one configured token.");
    }
}

DispatchResult CommandDispatcher::response(
    const Frame& request, const std::vector<std::uint8_t>& payload,
    bool closeAfterResponse) const {
    if (payload.size() > maxPayload_) {
        return error(request, ErrorCode::MESSAGE_TOO_LARGE,
                     "Response payload exceeds the configured limit.");
    }
    Frame result;
    result.version = protocol::kProtocolVersion;
    result.messageType = static_cast<std::uint8_t>(protocol::MessageType::RESPONSE);
    result.command = request.command;
    result.requestId = request.requestId;
    result.payload = payload;
    return DispatchResult{std::move(result), closeAfterResponse};
}

DispatchResult CommandDispatcher::error(const Frame& request, ErrorCode code,
                                        const std::string& message,
                                        bool closeAfterResponse) const {
    const std::size_t maximumMessageBytes =
        std::min<std::size_t>(maxPayload_ - 4U,
                              std::numeric_limits<std::uint16_t>::max());
    const std::string safeMessage = truncateUtf8(message, maximumMessageBytes);

    Frame result;
    result.version = protocol::kProtocolVersion;
    result.messageType = static_cast<std::uint8_t>(protocol::MessageType::ERROR);
    result.command = request.command;
    result.requestId = request.requestId;
    result.payload = protocol::encodeErrorPayload(code, safeMessage);
    return DispatchResult{std::move(result), closeAfterResponse};
}

DispatchResult CommandDispatcher::reject(const Frame& request, ErrorCode code,
                                         const std::string& message,
                                         bool closeAfterResponse) const {
    return error(request, code, message, closeAfterResponse);
}

DispatchResult CommandDispatcher::dispatch(const Frame& request,
                                            SessionState& session) {
    if (request.version != protocol::kProtocolVersion) {
        return error(request, ErrorCode::UNSUPPORTED_VERSION,
                     "Protocol version is not supported.");
    }
    if (request.messageType !=
        static_cast<std::uint8_t>(protocol::MessageType::REQUEST)) {
        return error(request, ErrorCode::INVALID_FRAME,
                     "Clients must send REQUEST messages.");
    }

    if (!isKnownCommand(request.command)) {
        return error(request, ErrorCode::UNKNOWN_COMMAND,
                     "Command code is not known by this server.");
    }

    const auto command = static_cast<Command>(request.command);
    if (!session.helloComplete) {
        if (command != Command::HELLO) {
            return error(request, ErrorCode::INVALID_ARGUMENTS,
                         "HELLO must be the first command on a connection.");
        }
        try {
            const std::uint8_t desiredVersion =
                protocol::decodeVersionPayload(request.payload);
            if (desiredVersion != protocol::kProtocolVersion) {
                return error(request, ErrorCode::UNSUPPORTED_VERSION,
                             "Requested protocol version is not supported.");
            }

            session.helloComplete = true;
            session.authenticated = !protectedMode_;
            return response(
                request, protocol::encodeVersionPayload(protocol::kProtocolVersion));
        } catch (const ProtocolError& exception) {
            return error(request, exception.code(), exception.what());
        }
    }

    if (command == Command::HELLO) {
        return error(request, ErrorCode::INVALID_ARGUMENTS,
                     "HELLO can only be sent once per connection.");
    }

    if (!session.authenticated) {
        if (command == Command::AUTH) {
            try {
                const std::string token =
                    protocol::decodeAuthPayload(request.payload);
                if (allowedTokens_.find(token) == allowedTokens_.end()) {
                    ++session.failedAuthAttempts;
                    const bool closeConnection = session.failedAuthAttempts >= 3;
                    return error(request, ErrorCode::INVALID_TOKEN,
                                 "Token was not accepted.", closeConnection);
                }
                session.authenticated = true;
                return response(request, {});
            } catch (const ProtocolError& exception) {
                return error(request, exception.code(), exception.what());
            }
        }
        if (command == Command::PING) {
            try {
                Reader reader(request.payload);
                reader.finish();
                return response(request, {});
            } catch (const ProtocolError& exception) {
                return error(request, exception.code(), exception.what());
            }
        }
        if (command == Command::QUIT) {
            try {
                Reader reader(request.payload);
                reader.finish();
                return response(request, {}, true);
            } catch (const ProtocolError& exception) {
                return error(request, exception.code(), exception.what());
            }
        }
        return error(request, ErrorCode::UNAUTHORIZED,
                     "AUTH is required before using this command.");
    }

    if (command == Command::AUTH) {
        return error(request, ErrorCode::INVALID_ARGUMENTS,
                     "AUTH can only be sent before authentication succeeds.");
    }

    return dispatchReadyCommand(request, session);
}

DispatchResult CommandDispatcher::dispatchReadyCommand(const Frame& request,
                                                        SessionState&) {
    const auto command = static_cast<Command>(request.command);
    try {
        if (command == Command::PING) {
            Reader reader(request.payload);
            reader.finish();
            return response(request, {});
        }

        if (command == Command::QUIT) {
            Reader reader(request.payload);
            reader.finish();
            return response(request, {}, true);
        }

        if (command == Command::CREATE) {
            const protocol::CreateRequest create =
                protocol::decodeCreateRequestPayload(request.payload);
            if (create.type.empty()) {
                throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                    "Task type must not be empty.");
            }
            if (create.priority > 100U) {
                throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                    "Task priority must be between 0 and 100.");
            }

            size_t id = 0;
            {
                std::lock_guard<std::mutex> lock(coreMutex_);
                id = manager_.createTask(create.type, create.priority,
                                         create.payload);
            }
            const std::vector<std::uint8_t> payload =
                protocol::encodeTaskIdPayload(std::to_string(id));
            return response(request, payload);
        }

        if (command == Command::GET) {
            const size_t id =
                parseTaskId(protocol::decodeTaskIdPayload(request.payload));

            Task task;
            {
                std::lock_guard<std::mutex> lock(coreMutex_);
                task = manager_.getTask(id);
            }
            return response(request, encodeRecord(task, maxPayload_));
        }

        if (command == Command::LIST) {
            const protocol::ListRequest listRequest =
                protocol::decodeListRequestPayload(request.payload);
            TaskStatus status = TaskStatus::QUEUED;
            if (listRequest.hasFilter) status = parseStatus(listRequest.status);

            Array<Task> tasks;
            {
                std::lock_guard<std::mutex> lock(coreMutex_);
                tasks = manager_.listTasks(listRequest.hasFilter, status);
            }
            if (tasks.size() > std::numeric_limits<std::uint32_t>::max()) {
                throw ProtocolError(ErrorCode::MESSAGE_TOO_LARGE,
                                    "Too many tasks to encode in one list response.");
            }

            Writer payloadWriter;
            payloadWriter.u32(static_cast<std::uint32_t>(tasks.size()));
            for (size_t i = 0; i < tasks.size(); ++i) {
                const std::vector<std::uint8_t> record =
                    encodeRecord(tasks.get(i), maxPayload_);
                if (payloadWriter.bytes().size() > maxPayload_ ||
                    record.size() > maxPayload_ - payloadWriter.bytes().size()) {
                    throw ProtocolError(
                        ErrorCode::MESSAGE_TOO_LARGE,
                        "List response exceeds the configured payload limit.");
                }
                payloadWriter.raw(record);
            }
            return response(request, payloadWriter.bytes());
        }

        if (command == Command::START_NEXT) {
            Reader reader(request.payload);
            reader.finish();

            Task task;
            bool started = false;
            {
                std::lock_guard<std::mutex> lock(coreMutex_);
                started = manager_.startNext(task);
            }
            if (!started) {
                return error(request, ErrorCode::QUEUE_EMPTY,
                             "There is no queued task to start.");
            }
            return response(request, encodeRecord(task, maxPayload_));
        }

        if (command == Command::COMPLETE || command == Command::CANCEL) {
            const size_t id =
                parseTaskId(protocol::decodeTaskIdPayload(request.payload));

            Task task;
            {
                std::lock_guard<std::mutex> lock(coreMutex_);
                if (command == Command::COMPLETE) {
                    manager_.completeTask(id);
                } else {
                    manager_.cancelTask(id);
                }
                task = manager_.getTask(id);
            }
            return response(request, encodeRecord(task, maxPayload_));
        }

        if (command == Command::FAIL) {
            const protocol::FailRequest failRequest =
                protocol::decodeFailRequestPayload(request.payload);
            const size_t id = parseTaskId(failRequest.id);

            Task task;
            {
                std::lock_guard<std::mutex> lock(coreMutex_);
                manager_.failTask(id, failRequest.error);
                task = manager_.getTask(id);
            }
            return response(request, encodeRecord(task, maxPayload_));
        }

        if (command == Command::STATS) {
            Reader reader(request.payload);
            reader.finish();

            Stats coreStats;
            {
                std::lock_guard<std::mutex> lock(coreMutex_);
                coreStats = manager_.getStats();
            }
            protocol::StatsRecord stats;
            stats.total = static_cast<std::uint64_t>(coreStats.total);
            stats.queued = static_cast<std::uint64_t>(coreStats.queued);
            stats.running = static_cast<std::uint64_t>(coreStats.running);
            stats.completed = static_cast<std::uint64_t>(coreStats.completed);
            stats.failed = static_cast<std::uint64_t>(coreStats.failed);
            stats.cancelled = static_cast<std::uint64_t>(coreStats.cancelled);
            stats.hasMaxPriority = coreStats.hasWaiting;
            if (stats.hasMaxPriority) {
                if (coreStats.maxPriority < 0 || coreStats.maxPriority > 100) {
                    throw ProtocolError(
                        ErrorCode::INTERNAL_ERROR,
                        "Stored task priority is outside the network range.");
                }
                stats.maxPriority = static_cast<std::uint8_t>(coreStats.maxPriority);
            }
            return response(request, protocol::encodeStats(stats));
        }

        return error(request, ErrorCode::UNKNOWN_COMMAND,
                     "Command code is not known by this server.");
    } catch (const ProtocolError& exception) {
        return error(request, exception.code(), exception.what());
    } catch (const std::out_of_range& exception) {
        return error(request, ErrorCode::NOT_FOUND, exception.what());
    } catch (const std::logic_error& exception) {
        return error(request, ErrorCode::INVALID_TRANSITION, exception.what());
    } catch (const std::exception&) {
        // Do not echo internal details: they may contain paths or other local
        // configuration. In particular, secrets are never included here.
        return error(request, ErrorCode::INTERNAL_ERROR,
                     "An internal server error occurred.");
    } catch (...) {
        return error(request, ErrorCode::INTERNAL_ERROR,
                     "An internal server error occurred.");
    }
}

}  // namespace server
}  // namespace taskctl
