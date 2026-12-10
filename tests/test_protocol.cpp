#include "../codec/protocol.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using taskctl::protocol::ErrorCode;
using taskctl::protocol::Frame;
using taskctl::protocol::ProtocolError;
using taskctl::protocol::TaskRecord;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::vector<std::uint8_t> bytes(std::initializer_list<unsigned int> values) {
    std::vector<std::uint8_t> result;
    result.reserve(values.size());
    for (unsigned int value : values) {
        result.push_back(static_cast<std::uint8_t>(value));
    }
    return result;
}

template <typename Function>
void expectProtocolError(Function function, ErrorCode expectedCode,
                         const std::string& description) {
    try {
        function();
    } catch (const ProtocolError& exception) {
        require(exception.code() == expectedCode,
                description + ": wrong protocol error code");
        return;
    }
    throw std::runtime_error(description + ": expected ProtocolError");
}

void testHeaderGoldenVector() {
    Frame frame;
    frame.version = 1;
    frame.messageType = 1;
    frame.command = 0x0003;
    frame.requestId = 0x0102030405060708ULL;
    frame.payload = bytes({0xaa, 0xbb});

    const std::vector<std::uint8_t> expected = bytes({
        0x54, 0x53, 0x4b, 0x31, 0x01, 0x01, 0x00, 0x03,
        0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
        0x00, 0x00, 0x00, 0x02, 0xaa, 0xbb});
    const std::vector<std::uint8_t> encoded =
        taskctl::protocol::encodeFrame(frame);
    require(encoded == expected, "20-byte header golden vector differs");

    const Frame decoded = taskctl::protocol::decodeFrame(expected, 16);
    require(decoded.version == 1 && decoded.messageType == 1 &&
                decoded.command == 3 &&
                decoded.requestId == 0x0102030405060708ULL &&
                decoded.payload == bytes({0xaa, 0xbb}),
            "header golden vector did not decode to its original fields");
}

void testCommandGoldenVectors() {
    using taskctl::protocol::Command;
    require(static_cast<std::uint16_t>(Command::HELLO) == 0x0001 &&
                static_cast<std::uint16_t>(Command::AUTH) == 0x0002 &&
                static_cast<std::uint16_t>(Command::PING) == 0x0003 &&
                static_cast<std::uint16_t>(Command::QUIT) == 0x0004 &&
                static_cast<std::uint16_t>(Command::CREATE) == 0x0101 &&
                static_cast<std::uint16_t>(Command::GET) == 0x0102 &&
                static_cast<std::uint16_t>(Command::LIST) == 0x0103 &&
                static_cast<std::uint16_t>(Command::START_NEXT) == 0x0104 &&
                static_cast<std::uint16_t>(Command::COMPLETE) == 0x0105 &&
                static_cast<std::uint16_t>(Command::FAIL) == 0x0106 &&
                static_cast<std::uint16_t>(Command::CANCEL) == 0x0107 &&
                static_cast<std::uint16_t>(Command::STATS) == 0x0108,
            "command code table differs from PROTOCOL.md");

    require(taskctl::protocol::encodeVersionPayload(1) == bytes({0x01}),
            "HELLO payload golden vector differs");
    require(taskctl::protocol::decodeVersionPayload(bytes({0x01})) == 1,
            "HELLO version payload did not decode");

    require(taskctl::protocol::encodeAuthPayload("a") ==
                bytes({0x00, 0x01, 0x61}),
            "AUTH payload golden vector differs");
    require(taskctl::protocol::decodeAuthPayload(bytes({0x00, 0x01, 0x61})) == "a",
            "AUTH payload did not decode");

    taskctl::protocol::CreateRequest create;
    create.type = "email";
    create.priority = 70;
    create.payload = "send";
    const auto createBytes = taskctl::protocol::encodeCreateRequestPayload(create);
    const auto expectedCreate = bytes({
        0x00, 0x05, 0x65, 0x6d, 0x61, 0x69, 0x6c, 0x46,
        0x00, 0x00, 0x00, 0x04, 0x73, 0x65, 0x6e, 0x64});
    require(createBytes == expectedCreate,
            "CREATE payload golden vector differs");
    const auto decodedCreate =
        taskctl::protocol::decodeCreateRequestPayload(expectedCreate);
    require(decodedCreate.type == "email" && decodedCreate.priority == 70 &&
                decodedCreate.payload == "send",
            "CREATE payload did not decode");

    const auto idBytes = bytes({0x00, 0x02, 0x34, 0x32});
    require(taskctl::protocol::encodeTaskIdPayload("42") == idBytes &&
                taskctl::protocol::decodeTaskIdPayload(idBytes) == "42",
            "GET/COMPLETE/CANCEL task ID payload golden vector differs");

    taskctl::protocol::ListRequest filtered;
    filtered.hasFilter = true;
    filtered.status = 4;
    const auto expectedFilteredList = bytes({0x01, 0x04});
    require(taskctl::protocol::encodeListRequestPayload(filtered) ==
                expectedFilteredList,
            "filtered LIST payload golden vector differs");
    const auto decodedList =
        taskctl::protocol::decodeListRequestPayload(expectedFilteredList);
    require(decodedList.hasFilter && decodedList.status == 4,
            "filtered LIST payload did not decode");

    taskctl::protocol::ListRequest unfiltered;
    require(taskctl::protocol::encodeListRequestPayload(unfiltered) ==
                bytes({0x00}),
            "unfiltered LIST payload golden vector differs");

    taskctl::protocol::FailRequest fail;
    fail.id = "42";
    fail.error = "oops";
    const auto expectedFail = bytes({
        0x00, 0x02, 0x34, 0x32, 0x00, 0x04, 0x6f, 0x6f, 0x70, 0x73});
    require(taskctl::protocol::encodeFailRequestPayload(fail) == expectedFail,
            "FAIL payload golden vector differs");
    const auto decodedFail =
        taskctl::protocol::decodeFailRequestPayload(expectedFail);
    require(decodedFail.id == "42" && decodedFail.error == "oops",
            "FAIL payload did not decode");

    // PING, QUIT, START_NEXT and STATS deliberately carry no payload.
    const std::uint16_t emptyPayloadCommands[] = {
        static_cast<std::uint16_t>(Command::PING),
        static_cast<std::uint16_t>(Command::QUIT),
        static_cast<std::uint16_t>(Command::START_NEXT),
        static_cast<std::uint16_t>(Command::STATS)};
    for (std::uint16_t command : emptyPayloadCommands) {
        Frame emptyRequest;
        emptyRequest.command = command;
        emptyRequest.requestId = 1;
        const auto wire = taskctl::protocol::encodeFrame(emptyRequest);
        require(wire.size() == taskctl::protocol::kHeaderSize &&
                    wire[16] == 0 && wire[17] == 0 && wire[18] == 0 &&
                    wire[19] == 0 &&
                    taskctl::protocol::decodeFrame(wire).payload.empty(),
                "empty command frame must have a zero-length payload");
    }
}

void testTaskRecordGoldenVector() {
    TaskRecord task;
    task.id = "42";
    task.type = "email";
    task.payload = "\xc3\xa9";
    task.priority = 70;
    task.status = 1;
    task.createdAtMs = 1700000000123ULL;
    task.updatedAtMs = 1700000000456ULL;

    const std::vector<std::uint8_t> expected = bytes({
        0x00, 0x02, 0x34, 0x32,
        0x00, 0x05, 0x65, 0x6d, 0x61, 0x69, 0x6c,
        0x00, 0x00, 0x00, 0x02, 0xc3, 0xa9,
        0x46, 0x01,
        0x00, 0x00, 0x01, 0x8b, 0xcf, 0xe5, 0x68, 0x7b,
        0x00, 0x00, 0x01, 0x8b, 0xcf, 0xe5, 0x69, 0xc8,
        0x00, 0x00});
    const std::vector<std::uint8_t> encoded =
        taskctl::protocol::encodeTaskRecord(task);
    require(encoded == expected,
            "task record UTF-8 / integer golden vector differs");

    const TaskRecord decoded = taskctl::protocol::decodeTaskRecord(expected);
    require(decoded.id == task.id && decoded.type == task.type &&
                decoded.payload == task.payload &&
                decoded.priority == task.priority &&
                decoded.status == task.status &&
                decoded.createdAtMs == task.createdAtMs &&
                decoded.updatedAtMs == task.updatedAtMs &&
                decoded.error.empty(),
            "task record golden vector did not round-trip");
}

void testBigEndianBoundariesAndStrings() {
    taskctl::protocol::Writer writer;
    writer.u16(0x1234);
    writer.u32(0x89abcdefU);
    writer.u64(0x0123456789abcdefULL);
    writer.boolean(false);
    writer.boolean(true);
    writer.shortString("A\xc3\xa9");
    writer.longString("\xe2\x98\x83");
    const std::vector<std::uint8_t> expected = bytes({
        0x12, 0x34,
        0x89, 0xab, 0xcd, 0xef,
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0x00, 0x01,
        0x00, 0x03, 0x41, 0xc3, 0xa9,
        0x00, 0x00, 0x00, 0x03, 0xe2, 0x98, 0x83});
    require(writer.bytes() == expected, "primitive golden vector differs");

    taskctl::protocol::Reader reader(expected);
    require(reader.u16() == 0x1234 && reader.u32() == 0x89abcdefU &&
                reader.u64() == 0x0123456789abcdefULL,
            "big-endian integers did not round-trip");
    require(!reader.boolean() && reader.boolean(),
            "boolean values did not round-trip");
    require(reader.shortString() == "A\xc3\xa9" &&
                reader.longString() == "\xe2\x98\x83",
            "UTF-8 strings did not round-trip");
    reader.finish();

    taskctl::protocol::Writer boundaries;
    boundaries.u16(0);
    boundaries.u16(std::numeric_limits<std::uint16_t>::max());
    boundaries.u32(0);
    boundaries.u32(std::numeric_limits<std::uint32_t>::max());
    boundaries.u64(0);
    boundaries.u64(std::numeric_limits<std::uint64_t>::max());
    taskctl::protocol::Reader boundaryReader(boundaries.bytes());
    require(boundaryReader.u16() == 0 &&
                boundaryReader.u16() == std::numeric_limits<std::uint16_t>::max() &&
                boundaryReader.u32() == 0 &&
                boundaryReader.u32() == std::numeric_limits<std::uint32_t>::max() &&
                boundaryReader.u64() == 0 &&
                boundaryReader.u64() == std::numeric_limits<std::uint64_t>::max(),
            "integer minimum/maximum boundaries did not round-trip");
    boundaryReader.finish();

    taskctl::protocol::Writer emptyStrings;
    emptyStrings.shortString("");
    emptyStrings.longString("");
    require(emptyStrings.bytes() == bytes({0x00, 0x00, 0x00, 0x00, 0x00, 0x00}),
            "zero-length short/long strings have the wrong encoding");

    std::string maximumShortString(65535, 'x');
    taskctl::protocol::Writer maximumWriter;
    maximumWriter.shortString(maximumShortString);
    taskctl::protocol::Reader maximumReader(maximumWriter.bytes());
    require(maximumReader.shortString() == maximumShortString,
            "uint16 maximum string length was not supported");
    maximumReader.finish();

    expectProtocolError(
        [] {
            taskctl::protocol::Writer tooLong;
            tooLong.shortString(std::string(65536, 'x'));
        },
        ErrorCode::INVALID_ARGUMENTS, "oversized short string");
}

void testMalformedFramesAndPayloads() {
    expectProtocolError(
        [] { (void)taskctl::protocol::decodeFrame(bytes({0x54, 0x53}), 10); },
        ErrorCode::INVALID_FRAME, "truncated frame header");

    Frame frame;
    frame.messageType = 1;
    frame.command = 3;
    frame.requestId = 9;
    const auto valid = taskctl::protocol::encodeFrame(frame);

    auto badMagic = valid;
    badMagic[0] = 0;
    expectProtocolError(
        [&] { (void)taskctl::protocol::decodeFrame(badMagic, 10); },
        ErrorCode::INVALID_FRAME, "false magic");

    auto badVersion = valid;
    badVersion[4] = 2;
    expectProtocolError(
        [&] { (void)taskctl::protocol::decodeFrame(badVersion, 10); },
        ErrorCode::UNSUPPORTED_VERSION, "unknown version");

    auto badType = valid;
    badType[5] = 4;
    expectProtocolError(
        [&] { (void)taskctl::protocol::decodeFrame(badType, 10); },
        ErrorCode::INVALID_FRAME, "unknown message type");

    auto extraByte = valid;
    extraByte.push_back(0);
    expectProtocolError(
        [&] { (void)taskctl::protocol::decodeFrame(extraByte, 10); },
        ErrorCode::INVALID_FRAME, "extra frame byte");

    auto announcedLength = valid;
    announcedLength[19] = 1;
    expectProtocolError(
        [&] { (void)taskctl::protocol::decodeFrame(announcedLength, 10); },
        ErrorCode::INVALID_FRAME, "truncated frame payload");

    Frame large;
    large.messageType = 1;
    large.payload = bytes({1, 2, 3});
    const auto largeBytes = taskctl::protocol::encodeFrame(large);
    expectProtocolError(
        [&] { (void)taskctl::protocol::decodeFrame(largeBytes, 2); },
        ErrorCode::MESSAGE_TOO_LARGE, "payload above configured limit");

    expectProtocolError(
        [] {
            const auto input = bytes({0xff});
            taskctl::protocol::Reader reader(input);
            (void)reader.boolean();
        },
        ErrorCode::INVALID_ARGUMENTS, "invalid boolean value");
    expectProtocolError(
        [] {
            const auto input = bytes({0x00, 0x01, 0xff});
            taskctl::protocol::Reader reader(input);
            (void)reader.shortString();
        },
        ErrorCode::INVALID_UTF8, "invalid UTF-8 string");
    expectProtocolError(
        [] {
            const auto input = bytes({0x00, 0x02, 0xc0, 0x80});
            taskctl::protocol::Reader reader(input);
            (void)reader.shortString();
        },
        ErrorCode::INVALID_UTF8, "overlong UTF-8 sequence");
    expectProtocolError(
        [] {
            const auto input = bytes({0x00, 0x01, 0xed});
            taskctl::protocol::Reader reader(input);
            (void)reader.shortString();
        },
        ErrorCode::INVALID_UTF8, "truncated UTF-8 sequence");
    expectProtocolError(
        [] {
            const auto input = bytes({0xff, 0xff, 0xff, 0xff});
            taskctl::protocol::Reader reader(input);
            (void)reader.longString();
        },
        ErrorCode::INVALID_ARGUMENTS,
        "untrusted maximum uint32 string length before allocation");
}

void testStatsAndErrorPayloads() {
    taskctl::protocol::StatsRecord stats;
    stats.total = 1;
    stats.queued = 1;
    stats.hasMaxPriority = true;
    stats.maxPriority = 100;
    const auto encodedStats = taskctl::protocol::encodeStats(stats);
    const std::vector<std::uint8_t> expectedStats = bytes({
        0, 0, 0, 0, 0, 0, 0, 1,
        0, 0, 0, 0, 0, 0, 0, 1,
        0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
        1, 100});
    require(encodedStats == expectedStats, "STATS binary vector differs");
    const auto decodedStats = taskctl::protocol::decodeStats(expectedStats);
    require(decodedStats.total == 1 && decodedStats.queued == 1 &&
                decodedStats.hasMaxPriority && decodedStats.maxPriority == 100,
            "STATS payload did not round-trip");

    const auto encodedError = taskctl::protocol::encodeErrorPayload(
        ErrorCode::NOT_FOUND, "нет");
    const std::vector<std::uint8_t> expectedError =
        bytes({0x00, 0x06, 0x00, 0x06, 0xd0, 0xbd, 0xd0, 0xb5, 0xd1, 0x82});
    require(encodedError == expectedError,
            "ERROR payload did not use the specified uint16 fields");
    const auto decodedError = taskctl::protocol::decodeErrorPayload(expectedError);
    require(decodedError.code == ErrorCode::NOT_FOUND &&
                decodedError.message == "нет",
            "ERROR payload did not round-trip");
}

}  // namespace

int main() {
    try {
        testHeaderGoldenVector();
        testCommandGoldenVectors();
        testTaskRecordGoldenVector();
        testBigEndianBoundariesAndStrings();
        testMalformedFramesAndPayloads();
        testStatsAndErrorPayloads();
        std::cout << "Protocol tests passed.\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "Protocol test failed: " << exception.what() << '\n';
        return 1;
    }
}
