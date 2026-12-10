#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace taskctl {
namespace protocol {

constexpr std::uint8_t kProtocolVersion = 1;
constexpr std::size_t kHeaderSize = 20;
constexpr std::uint32_t kDefaultMaxPayload = 1024U * 1024U;

enum class MessageType : std::uint8_t {
    REQUEST = 1,
    RESPONSE = 2,
    ERROR = 3
};

enum class Command : std::uint16_t {
    HELLO = 0x0001,
    AUTH = 0x0002,
    PING = 0x0003,
    QUIT = 0x0004,
    CREATE = 0x0101,
    GET = 0x0102,
    LIST = 0x0103,
    START_NEXT = 0x0104,
    COMPLETE = 0x0105,
    FAIL = 0x0106,
    CANCEL = 0x0107,
    STATS = 0x0108
};

enum class ErrorCode : std::uint16_t {
    INVALID_FRAME = 1,
    UNSUPPORTED_VERSION = 2,
    UNKNOWN_COMMAND = 3,
    UNAUTHORIZED = 4,
    INVALID_TOKEN = 5,
    NOT_FOUND = 6,
    INVALID_TRANSITION = 7,
    QUEUE_EMPTY = 8,
    MESSAGE_TOO_LARGE = 9,
    INVALID_UTF8 = 10,
    INVALID_ARGUMENTS = 11,
    INTERNAL_ERROR = 12
};

class ProtocolError : public std::runtime_error {
public:
    ProtocolError(ErrorCode code, const std::string& message);
    ErrorCode code() const noexcept;

private:
    ErrorCode code_;
};

struct Header {
    std::uint8_t version = kProtocolVersion;
    std::uint8_t messageType = static_cast<std::uint8_t>(MessageType::REQUEST);
    std::uint16_t command = 0;
    std::uint64_t requestId = 0;
    std::uint32_t payloadLength = 0;
};

struct Frame {
    std::uint8_t version = kProtocolVersion;
    std::uint8_t messageType = static_cast<std::uint8_t>(MessageType::REQUEST);
    std::uint16_t command = 0;
    std::uint64_t requestId = 0;
    std::vector<std::uint8_t> payload;
};

class Writer {
public:
    void u8(std::uint8_t value);
    void u16(std::uint16_t value);
    void u32(std::uint32_t value);
    void u64(std::uint64_t value);
    void boolean(bool value);
    void shortString(const std::string& value);
    void longString(const std::string& value);
    void raw(const std::vector<std::uint8_t>& bytes);
    void raw(const std::uint8_t* bytes, std::size_t length);

    const std::vector<std::uint8_t>& bytes() const noexcept;
    std::vector<std::uint8_t> take();

private:
    std::vector<std::uint8_t> bytes_;
};

class Reader {
public:
    explicit Reader(const std::vector<std::uint8_t>& bytes,
                    ErrorCode malformedCode = ErrorCode::INVALID_ARGUMENTS);

    std::uint8_t u8();
    std::uint16_t u16();
    std::uint32_t u32();
    std::uint64_t u64();
    bool boolean();
    std::string shortString();
    std::string longString();
    std::vector<std::uint8_t> raw(std::size_t length);
    void finish() const;
    std::size_t remaining() const noexcept;

private:
    std::string text(std::size_t length);
    void require(std::size_t length) const;

    const std::vector<std::uint8_t>& bytes_;
    std::size_t position_ = 0;
    ErrorCode malformedCode_;
};

struct TaskRecord {
    std::string id;
    std::string type;
    std::string payload;
    std::uint8_t priority = 0;
    std::uint8_t status = 1;
    std::uint64_t createdAtMs = 0;
    std::uint64_t updatedAtMs = 0;
    std::string error;
};

struct StatsRecord {
    std::uint64_t total = 0;
    std::uint64_t queued = 0;
    std::uint64_t running = 0;
    std::uint64_t completed = 0;
    std::uint64_t failed = 0;
    std::uint64_t cancelled = 0;
    bool hasMaxPriority = false;
    std::uint8_t maxPriority = 0;
};

struct ErrorPayload {
    ErrorCode code = ErrorCode::INTERNAL_ERROR;
    std::string message;
};

struct CreateRequest {
    std::string type;
    std::uint8_t priority = 0;
    std::string payload;
};

struct ListRequest {
    bool hasFilter = false;
    std::uint8_t status = 1;
};

struct FailRequest {
    std::string id;
    std::string error;
};

// Typed payload helpers are used by both the network client and server. Keeping
// command field order here makes the wire format easy to review and test.
std::vector<std::uint8_t> encodeVersionPayload(std::uint8_t version);
std::uint8_t decodeVersionPayload(const std::vector<std::uint8_t>& bytes);
std::vector<std::uint8_t> encodeAuthPayload(const std::string& token);
std::string decodeAuthPayload(const std::vector<std::uint8_t>& bytes);
std::vector<std::uint8_t> encodeCreateRequestPayload(const CreateRequest& request);
CreateRequest decodeCreateRequestPayload(const std::vector<std::uint8_t>& bytes);
std::vector<std::uint8_t> encodeTaskIdPayload(const std::string& id);
std::string decodeTaskIdPayload(const std::vector<std::uint8_t>& bytes);
std::vector<std::uint8_t> encodeListRequestPayload(const ListRequest& request);
ListRequest decodeListRequestPayload(const std::vector<std::uint8_t>& bytes);
std::vector<std::uint8_t> encodeFailRequestPayload(const FailRequest& request);
FailRequest decodeFailRequestPayload(const std::vector<std::uint8_t>& bytes);

Header decodeHeader(const std::uint8_t* bytes, std::size_t length);
Frame decodeFrame(const std::vector<std::uint8_t>& bytes,
                  std::uint32_t maxPayload = kDefaultMaxPayload);
std::vector<std::uint8_t> encodeFrame(const Frame& frame);

std::vector<std::uint8_t> encodeTaskRecord(const TaskRecord& task);
TaskRecord readTaskRecord(Reader& reader);
TaskRecord decodeTaskRecord(const std::vector<std::uint8_t>& bytes);

std::vector<std::uint8_t> encodeStats(const StatsRecord& stats);
StatsRecord decodeStats(const std::vector<std::uint8_t>& bytes);

std::vector<std::uint8_t> encodeErrorPayload(ErrorCode code,
                                              const std::string& message);
ErrorPayload decodeErrorPayload(const std::vector<std::uint8_t>& bytes);

bool isValidUtf8(const std::string& value) noexcept;
bool isKnownErrorCode(std::uint16_t value) noexcept;
std::string errorCodeName(ErrorCode code);
std::string statusName(std::uint8_t status);

}  // namespace protocol
}  // namespace taskctl
