#include "protocol.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace taskctl {
namespace protocol {
namespace {

constexpr std::uint8_t kMagic[4] = {'T', 'S', 'K', '1'};

[[noreturn]] void malformed(ErrorCode code, const std::string& message) {
    throw ProtocolError(code, message);
}

void validateText(const std::string& value) {
    if (!isValidUtf8(value)) {
        throw ProtocolError(ErrorCode::INVALID_UTF8,
                            "String is not valid UTF-8.");
    }
}

}  // namespace

ProtocolError::ProtocolError(ErrorCode code, const std::string& message)
    : std::runtime_error(message), code_(code) {}

ErrorCode ProtocolError::code() const noexcept {
    return code_;
}

void Writer::u8(std::uint8_t value) {
    bytes_.push_back(value);
}

void Writer::u16(std::uint16_t value) {
    bytes_.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xffU));
    bytes_.push_back(static_cast<std::uint8_t>(value & 0xffU));
}

void Writer::u32(std::uint32_t value) {
    bytes_.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xffU));
    bytes_.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xffU));
    bytes_.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xffU));
    bytes_.push_back(static_cast<std::uint8_t>(value & 0xffU));
}

void Writer::u64(std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        bytes_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

void Writer::boolean(bool value) {
    u8(value ? 1U : 0U);
}

void Writer::shortString(const std::string& value) {
    validateText(value);
    if (value.size() > std::numeric_limits<std::uint16_t>::max()) {
        throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                            "Short string is longer than 65535 bytes.");
    }
    u16(static_cast<std::uint16_t>(value.size()));
    raw(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
}

void Writer::longString(const std::string& value) {
    validateText(value);
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw ProtocolError(ErrorCode::MESSAGE_TOO_LARGE,
                            "Long string is larger than the protocol limit.");
    }
    u32(static_cast<std::uint32_t>(value.size()));
    raw(reinterpret_cast<const std::uint8_t*>(value.data()), value.size());
}

void Writer::raw(const std::vector<std::uint8_t>& bytes) {
    raw(bytes.data(), bytes.size());
}

void Writer::raw(const std::uint8_t* bytes, std::size_t length) {
    if (length == 0) return;
    if (bytes == nullptr) {
        throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                            "Cannot append a null byte buffer.");
    }
    bytes_.insert(bytes_.end(), bytes, bytes + length);
}

const std::vector<std::uint8_t>& Writer::bytes() const noexcept {
    return bytes_;
}

std::vector<std::uint8_t> Writer::take() {
    return std::move(bytes_);
}

Reader::Reader(const std::vector<std::uint8_t>& bytes, ErrorCode malformedCode)
    : bytes_(bytes), malformedCode_(malformedCode) {}

void Reader::require(std::size_t length) const {
    if (length > bytes_.size() - position_) {
        malformed(malformedCode_, "Payload ended before all fields were read.");
    }
}

std::uint8_t Reader::u8() {
    require(1);
    return bytes_[position_++];
}

std::uint16_t Reader::u16() {
    require(2);
    const std::uint16_t value =
        static_cast<std::uint16_t>(bytes_[position_]) << 8U |
        static_cast<std::uint16_t>(bytes_[position_ + 1]);
    position_ += 2;
    return value;
}

std::uint32_t Reader::u32() {
    require(4);
    const std::uint32_t value =
        static_cast<std::uint32_t>(bytes_[position_]) << 24U |
        static_cast<std::uint32_t>(bytes_[position_ + 1]) << 16U |
        static_cast<std::uint32_t>(bytes_[position_ + 2]) << 8U |
        static_cast<std::uint32_t>(bytes_[position_ + 3]);
    position_ += 4;
    return value;
}

std::uint64_t Reader::u64() {
    require(8);
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        value = (value << 8U) | bytes_[position_ + i];
    }
    position_ += 8;
    return value;
}

bool Reader::boolean() {
    const std::uint8_t value = u8();
    if (value > 1U) {
        malformed(malformedCode_, "Boolean fields must be encoded as 0 or 1.");
    }
    return value == 1U;
}

std::string Reader::text(std::size_t length) {
    require(length);
    if (length == 0) return {};
    std::string value(reinterpret_cast<const char*>(bytes_.data() + position_),
                      length);
    position_ += length;
    if (!isValidUtf8(value)) {
        throw ProtocolError(ErrorCode::INVALID_UTF8,
                            "String is not valid UTF-8.");
    }
    return value;
}

std::string Reader::shortString() {
    return text(u16());
}

std::string Reader::longString() {
    return text(u32());
}

std::vector<std::uint8_t> Reader::raw(std::size_t length) {
    require(length);
    const auto begin = bytes_.begin() + static_cast<std::ptrdiff_t>(position_);
    position_ += length;
    return std::vector<std::uint8_t>(begin,
                                     begin + static_cast<std::ptrdiff_t>(length));
}

void Reader::finish() const {
    if (position_ != bytes_.size()) {
        malformed(malformedCode_, "Payload contains unexpected trailing bytes.");
    }
}

std::size_t Reader::remaining() const noexcept {
    return bytes_.size() - position_;
}

Header decodeHeader(const std::uint8_t* bytes, std::size_t length) {
    if (bytes == nullptr || length != kHeaderSize) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "A frame header must contain exactly 20 bytes.");
    }
    if (std::memcmp(bytes, kMagic, sizeof(kMagic)) != 0) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "Frame magic does not match TSK1.");
    }

    Header header;
    header.version = bytes[4];
    header.messageType = bytes[5];
    header.command = static_cast<std::uint16_t>(bytes[6]) << 8U |
                     static_cast<std::uint16_t>(bytes[7]);
    for (std::size_t i = 8; i < 16; ++i) {
        header.requestId = (header.requestId << 8U) | bytes[i];
    }
    header.payloadLength = static_cast<std::uint32_t>(bytes[16]) << 24U |
                           static_cast<std::uint32_t>(bytes[17]) << 16U |
                           static_cast<std::uint32_t>(bytes[18]) << 8U |
                           static_cast<std::uint32_t>(bytes[19]);
    return header;
}

Frame decodeFrame(const std::vector<std::uint8_t>& bytes,
                  std::uint32_t maxPayload) {
    if (bytes.size() < kHeaderSize) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "Frame is shorter than its 20-byte header.");
    }
    const Header header = decodeHeader(bytes.data(), kHeaderSize);
    if (header.payloadLength > maxPayload) {
        throw ProtocolError(ErrorCode::MESSAGE_TOO_LARGE,
                            "Frame payload exceeds the configured limit.");
    }
    if (static_cast<std::size_t>(header.payloadLength) !=
        bytes.size() - kHeaderSize) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "Frame length does not match payload_length.");
    }
    if (header.version != kProtocolVersion) {
        throw ProtocolError(ErrorCode::UNSUPPORTED_VERSION,
                            "Protocol version is not supported.");
    }
    if (header.messageType < static_cast<std::uint8_t>(MessageType::REQUEST) ||
        header.messageType > static_cast<std::uint8_t>(MessageType::ERROR)) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "Unknown message type.");
    }

    Frame frame;
    frame.version = header.version;
    frame.messageType = header.messageType;
    frame.command = header.command;
    frame.requestId = header.requestId;
    frame.payload.assign(bytes.begin() + static_cast<std::ptrdiff_t>(kHeaderSize),
                         bytes.end());
    return frame;
}

std::vector<std::uint8_t> encodeFrame(const Frame& frame) {
    if (frame.payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw ProtocolError(ErrorCode::MESSAGE_TOO_LARGE,
                            "Frame payload is larger than uint32 can represent.");
    }

    Writer writer;
    writer.raw(kMagic, sizeof(kMagic));
    writer.u8(frame.version);
    writer.u8(frame.messageType);
    writer.u16(frame.command);
    writer.u64(frame.requestId);
    writer.u32(static_cast<std::uint32_t>(frame.payload.size()));
    writer.raw(frame.payload);
    return writer.take();
}

std::vector<std::uint8_t> encodeVersionPayload(std::uint8_t version) {
    Writer writer;
    writer.u8(version);
    return writer.take();
}

std::uint8_t decodeVersionPayload(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes);
    const std::uint8_t version = reader.u8();
    reader.finish();
    return version;
}

std::vector<std::uint8_t> encodeAuthPayload(const std::string& token) {
    Writer writer;
    writer.shortString(token);
    return writer.take();
}

std::string decodeAuthPayload(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes);
    const std::string token = reader.shortString();
    reader.finish();
    return token;
}

std::vector<std::uint8_t> encodeCreateRequestPayload(
    const CreateRequest& request) {
    Writer writer;
    writer.shortString(request.type);
    writer.u8(request.priority);
    writer.longString(request.payload);
    return writer.take();
}

CreateRequest decodeCreateRequestPayload(
    const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes);
    CreateRequest request;
    request.type = reader.shortString();
    request.priority = reader.u8();
    request.payload = reader.longString();
    reader.finish();
    return request;
}

std::vector<std::uint8_t> encodeTaskIdPayload(const std::string& id) {
    Writer writer;
    writer.shortString(id);
    return writer.take();
}

std::string decodeTaskIdPayload(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes);
    const std::string id = reader.shortString();
    reader.finish();
    return id;
}

std::vector<std::uint8_t> encodeListRequestPayload(const ListRequest& request) {
    Writer writer;
    writer.boolean(request.hasFilter);
    if (request.hasFilter) {
        if (request.status < 1U || request.status > 5U) {
            throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                "Unknown task status code.");
        }
        writer.u8(request.status);
    }
    return writer.take();
}

ListRequest decodeListRequestPayload(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes);
    ListRequest request;
    request.hasFilter = reader.boolean();
    if (request.hasFilter) {
        request.status = reader.u8();
        if (request.status < 1U || request.status > 5U) {
            throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                "Unknown task status code.");
        }
    }
    reader.finish();
    return request;
}

std::vector<std::uint8_t> encodeFailRequestPayload(const FailRequest& request) {
    Writer writer;
    writer.shortString(request.id);
    writer.shortString(request.error);
    return writer.take();
}

FailRequest decodeFailRequestPayload(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes);
    FailRequest request;
    request.id = reader.shortString();
    request.error = reader.shortString();
    reader.finish();
    return request;
}

std::vector<std::uint8_t> encodeTaskRecord(const TaskRecord& task) {
    if (task.priority > 100U) {
        throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                            "Task priority must be between 0 and 100.");
    }
    if (task.status < 1U || task.status > 5U) {
        throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                            "Task status code must be between 1 and 5.");
    }

    Writer writer;
    writer.shortString(task.id);
    writer.shortString(task.type);
    writer.longString(task.payload);
    writer.u8(task.priority);
    writer.u8(task.status);
    writer.u64(task.createdAtMs);
    writer.u64(task.updatedAtMs);
    writer.shortString(task.error);
    return writer.take();
}

TaskRecord readTaskRecord(Reader& reader) {
    TaskRecord task;
    task.id = reader.shortString();
    task.type = reader.shortString();
    task.payload = reader.longString();
    task.priority = reader.u8();
    task.status = reader.u8();
    task.createdAtMs = reader.u64();
    task.updatedAtMs = reader.u64();
    task.error = reader.shortString();

    if (task.priority > 100U) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "Task priority is outside the range 0 through 100.");
    }
    if (task.status < 1U || task.status > 5U) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "Unknown task status code.");
    }
    return task;
}

TaskRecord decodeTaskRecord(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes, ErrorCode::INVALID_FRAME);
    TaskRecord task = readTaskRecord(reader);
    reader.finish();
    return task;
}

std::vector<std::uint8_t> encodeStats(const StatsRecord& stats) {
    Writer writer;
    writer.u64(stats.total);
    writer.u64(stats.queued);
    writer.u64(stats.running);
    writer.u64(stats.completed);
    writer.u64(stats.failed);
    writer.u64(stats.cancelled);
    writer.boolean(stats.hasMaxPriority);
    if (stats.hasMaxPriority) {
        if (stats.maxPriority > 100U) {
            throw ProtocolError(ErrorCode::INVALID_ARGUMENTS,
                                "Maximum priority is outside the range 0 through 100.");
        }
        writer.u8(stats.maxPriority);
    }
    return writer.take();
}

StatsRecord decodeStats(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes, ErrorCode::INVALID_FRAME);
    StatsRecord stats;
    stats.total = reader.u64();
    stats.queued = reader.u64();
    stats.running = reader.u64();
    stats.completed = reader.u64();
    stats.failed = reader.u64();
    stats.cancelled = reader.u64();
    stats.hasMaxPriority = reader.boolean();
    if (stats.hasMaxPriority) {
        stats.maxPriority = reader.u8();
        if (stats.maxPriority > 100U) {
            throw ProtocolError(ErrorCode::INVALID_FRAME,
                                "Maximum priority is outside the range 0 through 100.");
        }
    }
    reader.finish();
    return stats;
}

std::vector<std::uint8_t> encodeErrorPayload(ErrorCode code,
                                              const std::string& message) {
    validateText(message);
    if (message.size() > std::numeric_limits<std::uint16_t>::max()) {
        throw ProtocolError(ErrorCode::MESSAGE_TOO_LARGE,
                            "Error message is longer than 65535 bytes.");
    }
    Writer writer;
    writer.u16(static_cast<std::uint16_t>(code));
    writer.u16(static_cast<std::uint16_t>(message.size()));
    writer.raw(reinterpret_cast<const std::uint8_t*>(message.data()),
               message.size());
    return writer.take();
}

ErrorPayload decodeErrorPayload(const std::vector<std::uint8_t>& bytes) {
    Reader reader(bytes, ErrorCode::INVALID_FRAME);
    const std::uint16_t rawCode = reader.u16();
    if (!isKnownErrorCode(rawCode)) {
        throw ProtocolError(ErrorCode::INVALID_FRAME,
                            "Unknown error code in ERROR payload.");
    }
    ErrorPayload payload;
    payload.code = static_cast<ErrorCode>(rawCode);
    payload.message = reader.shortString();
    reader.finish();
    return payload;
}

bool isValidUtf8(const std::string& value) noexcept {
    const auto* bytes = reinterpret_cast<const unsigned char*>(value.data());
    std::size_t i = 0;
    while (i < value.size()) {
        const unsigned char first = bytes[i];
        if (first <= 0x7fU) {
            ++i;
            continue;
        }

        std::uint32_t codePoint = 0;
        std::size_t continuationCount = 0;
        std::uint32_t minimumValue = 0;
        if (first >= 0xc2U && first <= 0xdfU) {
            codePoint = first & 0x1fU;
            continuationCount = 1;
            minimumValue = 0x80U;
        } else if (first >= 0xe0U && first <= 0xefU) {
            codePoint = first & 0x0fU;
            continuationCount = 2;
            minimumValue = 0x800U;
        } else if (first >= 0xf0U && first <= 0xf4U) {
            codePoint = first & 0x07U;
            continuationCount = 3;
            minimumValue = 0x10000U;
        } else {
            return false;
        }

        if (continuationCount > value.size() - i - 1) return false;
        for (std::size_t j = 1; j <= continuationCount; ++j) {
            const unsigned char next = bytes[i + j];
            if ((next & 0xc0U) != 0x80U) return false;
            codePoint = (codePoint << 6U) | (next & 0x3fU);
        }
        if (codePoint < minimumValue || codePoint > 0x10ffffU ||
            (codePoint >= 0xd800U && codePoint <= 0xdfffU)) {
            return false;
        }
        i += continuationCount + 1;
    }
    return true;
}

bool isKnownErrorCode(std::uint16_t value) noexcept {
    return value >= static_cast<std::uint16_t>(ErrorCode::INVALID_FRAME) &&
           value <= static_cast<std::uint16_t>(ErrorCode::INTERNAL_ERROR);
}

std::string errorCodeName(ErrorCode code) {
    switch (code) {
        case ErrorCode::INVALID_FRAME: return "INVALID_FRAME";
        case ErrorCode::UNSUPPORTED_VERSION: return "UNSUPPORTED_VERSION";
        case ErrorCode::UNKNOWN_COMMAND: return "UNKNOWN_COMMAND";
        case ErrorCode::UNAUTHORIZED: return "UNAUTHORIZED";
        case ErrorCode::INVALID_TOKEN: return "INVALID_TOKEN";
        case ErrorCode::NOT_FOUND: return "NOT_FOUND";
        case ErrorCode::INVALID_TRANSITION: return "INVALID_TRANSITION";
        case ErrorCode::QUEUE_EMPTY: return "QUEUE_EMPTY";
        case ErrorCode::MESSAGE_TOO_LARGE: return "MESSAGE_TOO_LARGE";
        case ErrorCode::INVALID_UTF8: return "INVALID_UTF8";
        case ErrorCode::INVALID_ARGUMENTS: return "INVALID_ARGUMENTS";
        case ErrorCode::INTERNAL_ERROR: return "INTERNAL_ERROR";
    }
    return "UNKNOWN_ERROR";
}

std::string statusName(std::uint8_t status) {
    switch (status) {
        case 1: return "QUEUED";
        case 2: return "RUNNING";
        case 3: return "COMPLETED";
        case 4: return "FAILED";
        case 5: return "CANCELLED";
        default: return "UNKNOWN";
    }
}

}  // namespace protocol
}  // namespace taskctl
