#include "command_handler.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace taskctl {
namespace server {
namespace {

using protocol::Command;
using protocol::ErrorCode;
using protocol::Frame;
using protocol::Reader;
using protocol::Writer;

bool knownCommand(std::uint16_t code) {
    return (code >= 1 && code <= 4) || (code >= 0x0101 && code <= 0x0108);
}

size_t taskId(const std::string& text) {
    if (text.empty())
        throw protocol::ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                      "Task ID must be a positive number.");
    for (char c : text) {
        if (c < '0' || c > '9')
            throw protocol::ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                          "Task ID must be a positive number.");
    }
    try {
        std::size_t used = 0;
        const unsigned long long id = std::stoull(text, &used);
        if (text.empty() || used != text.size() || id == 0 ||
            id > std::numeric_limits<size_t>::max()) {
            throw std::invalid_argument("invalid id");
        }
        return static_cast<size_t>(id);
    } catch (const std::exception&) {
        throw protocol::ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                      "Task ID must be a positive number.");
    }
}

TaskStatus taskStatus(std::uint8_t code) {
    switch (code) {
        case 1: return TaskStatus::QUEUED;
        case 2: return TaskStatus::RUNNING;
        case 3: return TaskStatus::COMPLETED;
        case 4: return TaskStatus::FAILED;
        case 5: return TaskStatus::CANCELLED;
        default:
            throw protocol::ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                          "Unknown task status.");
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
    return 1;
}

protocol::TaskRecord taskRecord(const Task& task) {
    if (task.getPriority() < 0 || task.getPriority() > 100 ||
        task.getCreatedAt() < 0 || task.getUpdatedAt() < 0)
        throw protocol::ProtocolError(ErrorCode::INTERNAL_ERROR,
                                      "Stored task fields are outside protocol limits.");

    protocol::TaskRecord result;
    result.id = std::to_string(task.getId());
    result.type = task.getTypeName();
    result.payload = task.getPayload();
    result.priority = static_cast<std::uint8_t>(task.getPriority());
    result.status = statusCode(task.getStatus());
    result.createdAtMs = static_cast<std::uint64_t>(task.getCreatedAt()) * 1000;
    result.updatedAtMs = static_cast<std::uint64_t>(task.getUpdatedAt()) * 1000;
    result.error = task.getErrorMessage();
    return result;
}

std::vector<std::uint8_t> encodeTask(const Task& task) {
    return protocol::encodeTaskRecord(taskRecord(task));
}

}  // namespace

CommandDispatcher::CommandDispatcher(
    TaskManager& manager, bool protectedMode,
    std::unordered_set<std::string> allowedTokens, std::uint32_t maxPayload)
    : manager_(manager), protectedMode_(protectedMode),
      allowedTokens_(std::move(allowedTokens)), maxPayload_(maxPayload) {
    if (maxPayload_ < 4)
        throw std::invalid_argument("Maximum payload must be at least 4 bytes.");
    if (protectedMode_ && allowedTokens_.empty())
        throw std::invalid_argument("Protected mode needs at least one token.");
}

DispatchResult CommandDispatcher::response(const Frame& request,
                                            const std::vector<std::uint8_t>& data,
                                            bool close) const {
    if (data.size() > maxPayload_)
        return error(request, ErrorCode::MESSAGE_TOO_LARGE,
                     "Response exceeds the configured payload limit.");

    Frame reply;
    reply.messageType = static_cast<std::uint8_t>(protocol::MessageType::RESPONSE);
    reply.command = request.command;
    reply.requestId = request.requestId;
    reply.payload = data;
    return {std::move(reply), close};
}

DispatchResult CommandDispatcher::error(const Frame& request, ErrorCode code,
                                         const std::string& message,
                                         bool close) const {
    const std::size_t maxMessage = std::min<std::size_t>(
        maxPayload_ - 4, std::numeric_limits<std::uint16_t>::max());
    std::string text = message.substr(0, maxMessage);
    while (!text.empty() && !protocol::isValidUtf8(text)) text.pop_back();

    Frame reply;
    reply.messageType = static_cast<std::uint8_t>(protocol::MessageType::ERROR);
    reply.command = request.command;
    reply.requestId = request.requestId;
    reply.payload = protocol::encodeErrorPayload(code, text);
    return {std::move(reply), close};
}

DispatchResult CommandDispatcher::reject(const Frame& request, ErrorCode code,
                                          const std::string& message,
                                          bool close) const {
    return error(request, code, message, close);
}

DispatchResult CommandDispatcher::dispatch(const Frame& request,
                                            SessionState& session) {
    using protocol::MessageType;
    if (request.version != protocol::kProtocolVersion)
        return error(request, ErrorCode::UNSUPPORTED_VERSION,
                     "Protocol version is not supported.");
    if (request.messageType != static_cast<std::uint8_t>(MessageType::REQUEST))
        return error(request, ErrorCode::INVALID_FRAME,
                     "Expected a REQUEST message.");
    if (!knownCommand(request.command))
        return error(request, ErrorCode::UNKNOWN_COMMAND, "Unknown command.");

    const Command command = static_cast<Command>(request.command);
    if (!session.helloComplete) {
        if (command != Command::HELLO)
            return error(request, ErrorCode::INVALID_ARGUMENTS,
                         "HELLO must be the first command.");
        try {
            if (protocol::decodeVersionPayload(request.payload) !=
                protocol::kProtocolVersion)
                return error(request, ErrorCode::UNSUPPORTED_VERSION,
                             "Requested protocol version is not supported.");
            session.helloComplete = true;
            session.authenticated = !protectedMode_;
            return response(request, protocol::encodeVersionPayload(
                                        protocol::kProtocolVersion));
        } catch (const protocol::ProtocolError& exception) {
            return error(request, exception.code(), exception.what());
        }
    }

    if (command == Command::HELLO)
        return error(request, ErrorCode::INVALID_ARGUMENTS,
                     "HELLO can only be sent once.");

    if (!session.authenticated) {
        if (command == Command::PING || command == Command::QUIT) {
            try {
                Reader reader(request.payload);
                reader.finish();
                return response(request, {}, command == Command::QUIT);
            } catch (const protocol::ProtocolError& exception) {
                return error(request, exception.code(), exception.what());
            }
        }
        if (command != Command::AUTH)
            return error(request, ErrorCode::UNAUTHORIZED,
                         "Authenticate before using this command.");

        try {
            const std::string token = protocol::decodeAuthPayload(request.payload);
            if (allowedTokens_.count(token)) {
                session.authenticated = true;
                return response(request, {});
            }
            ++session.failedAuthAttempts;
            return error(request, ErrorCode::INVALID_TOKEN,
                         "Token was not accepted.",
                         session.failedAuthAttempts >= 3);
        } catch (const protocol::ProtocolError& exception) {
            return error(request, exception.code(), exception.what());
        }
    }

    if (command == Command::AUTH)
        return error(request, ErrorCode::INVALID_ARGUMENTS,
                     "AUTH can only be sent before authentication.");

    try {
        Reader reader(request.payload);
        Writer writer;
        switch (command) {
            case Command::PING:
            case Command::QUIT:
                reader.finish();
                return response(request, {}, command == Command::QUIT);

            case Command::CREATE: {
                const protocol::CreateRequest create =
                    protocol::decodeCreateRequestPayload(request.payload);
                if (create.type.empty() || create.priority > 100)
                    return error(request, ErrorCode::INVALID_ARGUMENTS,
                                 "Type is required and priority must be 0-100.");
                std::size_t id;
                {
                    std::lock_guard<std::mutex> lock(coreMutex_);
                    id = manager_.createTask(create.type, create.priority,
                                             create.payload);
                }
                return response(request,
                                protocol::encodeTaskIdPayload(std::to_string(id)));
            }

            case Command::GET: {
                const std::size_t id = taskId(reader.shortString());
                reader.finish();
                Task task;
                {
                    std::lock_guard<std::mutex> lock(coreMutex_);
                    task = manager_.getTask(id);
                }
                return response(request, encodeTask(task));
            }

            case Command::LIST: {
                const protocol::ListRequest filter =
                    protocol::decodeListRequestPayload(request.payload);
                Array<Task> tasks;
                {
                    std::lock_guard<std::mutex> lock(coreMutex_);
                    tasks = manager_.listTasks(
                        filter.hasFilter,
                        filter.hasFilter ? taskStatus(filter.status)
                                         : TaskStatus::QUEUED);
                }
                writer.u32(static_cast<std::uint32_t>(tasks.size()));
                for (std::size_t i = 0; i < tasks.size(); ++i) {
                    const auto item = encodeTask(tasks.get(i));
                    if (item.size() > maxPayload_ - writer.bytes().size())
                        return error(request, ErrorCode::MESSAGE_TOO_LARGE,
                                     "LIST response is too large.");
                    writer.raw(item);
                }
                return response(request, writer.bytes());
            }

            case Command::START_NEXT: {
                reader.finish();
                Task task;
                bool started;
                {
                    std::lock_guard<std::mutex> lock(coreMutex_);
                    started = manager_.startNext(task);
                }
                if (!started)
                    return error(request, ErrorCode::QUEUE_EMPTY,
                                 "There is no queued task.");
                return response(request, encodeTask(task));
            }

            case Command::COMPLETE:
            case Command::CANCEL: {
                const std::size_t id = taskId(reader.shortString());
                reader.finish();
                Task task;
                {
                    std::lock_guard<std::mutex> lock(coreMutex_);
                    if (command == Command::COMPLETE)
                        manager_.completeTask(id);
                    else
                        manager_.cancelTask(id);
                    task = manager_.getTask(id);
                }
                return response(request, encodeTask(task));
            }

            case Command::FAIL: {
                const protocol::FailRequest fail =
                    protocol::decodeFailRequestPayload(request.payload);
                const std::size_t id = taskId(fail.id);
                Task task;
                {
                    std::lock_guard<std::mutex> lock(coreMutex_);
                    manager_.failTask(id, fail.error);
                    task = manager_.getTask(id);
                }
                return response(request, encodeTask(task));
            }

            case Command::STATS: {
                reader.finish();
                Stats core;
                {
                    std::lock_guard<std::mutex> lock(coreMutex_);
                    core = manager_.getStats();
                }
                protocol::StatsRecord stats;
                stats.total = core.total;
                stats.queued = core.queued;
                stats.running = core.running;
                stats.completed = core.completed;
                stats.failed = core.failed;
                stats.cancelled = core.cancelled;
                stats.hasMaxPriority = core.hasWaiting;
                if (stats.hasMaxPriority) {
                    if (core.maxPriority < 0 || core.maxPriority > 100)
                        return error(request, ErrorCode::INTERNAL_ERROR,
                                     "Stored task priority is invalid.");
                    stats.maxPriority = static_cast<std::uint8_t>(core.maxPriority);
                }
                return response(request, protocol::encodeStats(stats));
            }

            default:
                return error(request, ErrorCode::UNKNOWN_COMMAND,
                             "Unknown command.");
        }
    } catch (const protocol::ProtocolError& exception) {
        return error(request, exception.code(), exception.what());
    } catch (const std::out_of_range& exception) {
        return error(request, ErrorCode::NOT_FOUND, exception.what());
    } catch (const std::logic_error& exception) {
        return error(request, ErrorCode::INVALID_TRANSITION, exception.what());
    } catch (const std::exception&) {
        return error(request, ErrorCode::INTERNAL_ERROR,
                     "An internal server error occurred.");
    }
}

}  // namespace server
}  // namespace taskctl
