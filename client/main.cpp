#include "client.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Options {
    std::string serverAddress;
    std::string tokenFile;
    std::string command;
    std::vector<std::string> commandArguments;
    std::uint32_t timeoutMs = 5000;
    std::uint32_t maxPayload = taskctl::protocol::kDefaultMaxPayload;
    bool debug = false;
    bool showHelp = false;
};

std::uint32_t parseUnsigned(const std::string& text, const std::string& name,
                            std::uint32_t maximum) {
    if (text.empty()) {
        throw std::invalid_argument(name + " must be a positive integer.");
    }
    unsigned long long value = 0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end || value > maximum) {
        throw std::invalid_argument(name + " is outside the allowed range.");
    }
    return static_cast<std::uint32_t>(value);
}

std::string requireValue(int& index, int argc, char* argv[],
                         const std::string& option) {
    if (index + 1 >= argc) {
        throw std::invalid_argument("Missing value after " + option + ".");
    }
    return argv[++index];
}

Options parseOptions(int argc, char* argv[]) {
    Options options;
    const char* addressFromEnvironment = std::getenv("TASKCTL_SERVER");
    if (addressFromEnvironment != nullptr) {
        options.serverAddress = addressFromEnvironment;
    }

    bool commandFound = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            options.showHelp = true;
        } else if (!commandFound && argument == "--server") {
            options.serverAddress = requireValue(i, argc, argv, argument);
        } else if (!commandFound && argument == "--token-file") {
            options.tokenFile = requireValue(i, argc, argv, argument);
        } else if (!commandFound &&
                   (argument == "--timeout-ms" || argument == "--timeout")) {
            options.timeoutMs = parseUnsigned(
                requireValue(i, argc, argv, argument), argument,
                std::numeric_limits<std::uint32_t>::max());
        } else if (!commandFound && argument == "--max-payload") {
            options.maxPayload = parseUnsigned(
                requireValue(i, argc, argv, argument), argument,
                64U * 1024U * 1024U);
        } else if (!commandFound && argument == "--debug") {
            options.debug = true;
        } else if (!commandFound && argument.rfind("--", 0) == 0) {
            throw std::invalid_argument("Unknown client option: " + argument);
        } else if (!commandFound) {
            options.command = argument;
            commandFound = true;
        } else {
            options.commandArguments.push_back(argument);
        }
    }

    if (options.serverAddress.empty()) {
        options.serverAddress = "127.0.0.1:9000";
    }
    if (options.timeoutMs == 0U) {
        throw std::invalid_argument("Timeout must be greater than zero.");
    }
    if (options.maxPayload < 4U) {
        throw std::invalid_argument("Maximum payload must be at least 4 bytes.");
    }
    if (options.command.empty() && !options.showHelp) options.command = "shell";
    return options;
}

std::string readTokenFile(const std::string& path) {
    std::ifstream input(path);
    if (!input.is_open()) {
        throw std::runtime_error("Could not open token file: " + path);
    }

    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        return line;
    }
    if (input.bad()) {
        throw std::runtime_error("Could not read token file: " + path);
    }
    throw std::runtime_error("Token file does not contain a token.");
}

std::string loadToken(const Options& options) {
    if (!options.tokenFile.empty()) return readTokenFile(options.tokenFile);
    const char* tokenFromEnvironment = std::getenv("TASKCTL_TOKEN");
    return tokenFromEnvironment == nullptr ? std::string() : tokenFromEnvironment;
}

void printHelp() {
    std::cout
        << "Usage: taskctl [connection options] COMMAND [arguments]\n"
        << "       taskctl [connection options] shell\n\n"
        << "Connection options (must appear before COMMAND):\n"
        << "  --server HOST:PORT       Server address (or TASKCTL_SERVER)\n"
        << "  --token-file PATH        Token file (or TASKCTL_TOKEN environment variable)\n"
        << "  --timeout-ms MS          Connect/read/write timeout (default 5000)\n"
        << "  --max-payload BYTES      Maximum frame payload (default 1048576)\n"
        << "  --debug                  Log frame metadata; AUTH data stays hidden\n\n"
        << "Commands:\n"
        << "  ping | quit | create --type TYPE --priority 0..100 --payload TEXT\n"
        << "  get ID | list [--status queued|running|completed|failed|cancelled]\n"
        << "  start-next | complete ID | fail ID --error TEXT | cancel ID | stats\n\n"
        << "Examples:\n"
        << "  taskctl --server 127.0.0.1:9000 ping\n"
        << "  taskctl --server 127.0.0.1:9000 create --type email --priority 70 --payload send\n"
        << "  taskctl --server 127.0.0.1:9000 --token-file ./token.txt shell\n";
}

void printCommandHelp() {
    std::cout << "Available: ping, create, get, list, start-next, complete, "
                 "fail, cancel, stats, quit (or exit).\n";
}

std::uint8_t parseStatus(const std::string& text) {
    std::string value = text;
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    if (value == "QUEUED") return 1;
    if (value == "RUNNING") return 2;
    if (value == "COMPLETED") return 3;
    if (value == "FAILED") return 4;
    if (value == "CANCELLED") return 5;
    throw std::invalid_argument(
        "Status must be queued, running, completed, failed, or cancelled.");
}

std::uint8_t parsePriority(const std::string& text) {
    return static_cast<std::uint8_t>(
        parseUnsigned(text, "Priority", 100U));
}

void requireArgumentCount(const std::vector<std::string>& arguments,
                          std::size_t expected, const std::string& command) {
    if (arguments.size() != expected) {
        throw std::invalid_argument("Usage error for command '" + command + "'.");
    }
}

void printTask(const taskctl::protocol::TaskRecord& task) {
    std::cout << "Задание #" << task.id << " ["
              << taskctl::protocol::statusName(task.status) << "]\n"
              << "  Тип:            " << task.type << '\n'
              << "  Приоритет:      " << static_cast<unsigned int>(task.priority)
              << '\n'
              << "  Создано (UTC):  " << task.createdAtMs << " ms\n"
              << "  Изменено (UTC): " << task.updatedAtMs << " ms\n"
              << "  Данные:         " << task.payload << '\n';
    if (!task.error.empty()) std::cout << "  Ошибка:         " << task.error << '\n';
}

std::vector<std::uint8_t> encodeId(const std::string& id) {
    return taskctl::protocol::encodeTaskIdPayload(id);
}

bool executeCommand(taskctl::client::ClientConnection& connection,
                    const std::vector<std::string>& words) {
    if (words.empty()) return true;
    const std::string& command = words[0];
    const std::vector<std::string> arguments(words.begin() + 1, words.end());
    using taskctl::protocol::Command;
    using taskctl::protocol::Reader;

    if (command == "help") {
        requireArgumentCount(arguments, 0, command);
        printCommandHelp();
        return true;
    }
    if (command == "ping") {
        requireArgumentCount(arguments, 0, command);
        (void)connection.call(Command::PING);
        std::cout << "Сервер доступен (pong).\n";
        return true;
    }
    if (command == "quit" || command == "exit") {
        requireArgumentCount(arguments, 0, command);
        (void)connection.call(Command::QUIT);
        std::cout << "Сеанс закрыт.\n";
        return false;
    }
    if (command == "create") {
        std::string type;
        std::string payload;
        std::string priorityText;
        bool hasType = false;
        bool hasPayload = false;
        bool hasPriority = false;
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            if (arguments[i] == "--type" && i + 1 < arguments.size()) {
                type = arguments[++i];
                hasType = true;
            } else if (arguments[i] == "--priority" &&
                       i + 1 < arguments.size()) {
                priorityText = arguments[++i];
                hasPriority = true;
            } else if (arguments[i] == "--payload" &&
                       i + 1 < arguments.size()) {
                payload = arguments[++i];
                hasPayload = true;
            } else {
                throw std::invalid_argument(
                    "Usage: create --type TYPE --priority 0..100 --payload TEXT");
            }
        }
        if (!hasType || !hasPayload || !hasPriority) {
            throw std::invalid_argument(
                "Usage: create --type TYPE --priority 0..100 --payload TEXT");
        }
        taskctl::protocol::CreateRequest request;
        request.type = type;
        request.priority = parsePriority(priorityText);
        request.payload = payload;
        const std::vector<std::uint8_t> response = connection.call(
            Command::CREATE,
            taskctl::protocol::encodeCreateRequestPayload(request));
        const std::string id = taskctl::protocol::decodeTaskIdPayload(response);
        std::cout << "Создано задание #" << id << ".\n";
        return true;
    }
    if (command == "get") {
        requireArgumentCount(arguments, 1, command);
        const auto response = connection.call(Command::GET, encodeId(arguments[0]));
        printTask(taskctl::protocol::decodeTaskRecord(response));
        return true;
    }
    if (command == "list") {
        bool hasStatus = false;
        std::uint8_t status = 1;
        for (std::size_t i = 0; i < arguments.size(); ++i) {
            if (arguments[i] == "--status" && i + 1 < arguments.size()) {
                status = parseStatus(arguments[++i]);
                hasStatus = true;
            } else {
                throw std::invalid_argument(
                    "Usage: list [--status queued|running|completed|failed|cancelled]");
            }
        }
        taskctl::protocol::ListRequest request;
        request.hasFilter = hasStatus;
        request.status = status;
        const auto response = connection.call(
            Command::LIST, taskctl::protocol::encodeListRequestPayload(request));
        Reader reader(response, taskctl::protocol::ErrorCode::INVALID_FRAME);
        const std::uint32_t count = reader.u32();
        if (count == 0) {
            std::cout << "Список заданий пуст.\n";
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            printTask(taskctl::protocol::readTaskRecord(reader));
            if (i + 1 < count) std::cout << "------------------------------\n";
        }
        reader.finish();
        return true;
    }
    if (command == "start-next") {
        requireArgumentCount(arguments, 0, command);
        const auto response = connection.call(Command::START_NEXT);
        printTask(taskctl::protocol::decodeTaskRecord(response));
        return true;
    }
    if (command == "complete" || command == "cancel") {
        requireArgumentCount(arguments, 1, command);
        const auto request = encodeId(arguments[0]);
        const auto response = connection.call(
            command == "complete" ? Command::COMPLETE : Command::CANCEL,
            request);
        printTask(taskctl::protocol::decodeTaskRecord(response));
        return true;
    }
    if (command == "fail") {
        if (arguments.size() != 3 || arguments[1] != "--error") {
            throw std::invalid_argument("Usage: fail ID --error TEXT");
        }
        taskctl::protocol::FailRequest request;
        request.id = arguments[0];
        request.error = arguments[2];
        const auto response = connection.call(
            Command::FAIL,
            taskctl::protocol::encodeFailRequestPayload(request));
        printTask(taskctl::protocol::decodeTaskRecord(response));
        return true;
    }
    if (command == "stats") {
        requireArgumentCount(arguments, 0, command);
        const auto response = connection.call(Command::STATS);
        const taskctl::protocol::StatsRecord stats =
            taskctl::protocol::decodeStats(response);
        std::cout << "Всего:       " << stats.total << '\n'
                  << "В очереди:   " << stats.queued << '\n'
                  << "Выполняются: " << stats.running << '\n'
                  << "Завершено:   " << stats.completed << '\n'
                  << "С ошибкой:   " << stats.failed << '\n'
                  << "Отменено:    " << stats.cancelled << '\n'
                  << "Макс. приоритет в очереди: ";
        if (stats.hasMaxPriority) {
            std::cout << static_cast<unsigned int>(stats.maxPriority) << '\n';
        } else {
            std::cout << "нет\n";
        }
        return true;
    }

    throw std::invalid_argument("Unknown command: " + command);
}

std::vector<std::string> tokenizeShellLine(const std::string& line) {
    std::vector<std::string> words;
    std::string current;
    char quote = '\0';
    bool tokenStarted = false;
    bool escaping = false;

    for (char character : line) {
        if (escaping) {
            current += character;
            tokenStarted = true;
            escaping = false;
            continue;
        }
        if (character == '\\' && quote != '\'') {
            escaping = true;
            tokenStarted = true;
            continue;
        }
        if (quote != '\0') {
            if (character == quote) {
                quote = '\0';
            } else {
                current += character;
            }
            tokenStarted = true;
            continue;
        }
        if (character == '\'' || character == '"') {
            quote = character;
            tokenStarted = true;
        } else if (character == ' ' || character == '\t') {
            if (tokenStarted) {
                words.push_back(current);
                current.clear();
                tokenStarted = false;
            }
        } else {
            current += character;
            tokenStarted = true;
        }
    }
    if (escaping) current += '\\';
    if (quote != '\0') throw std::invalid_argument("Unclosed quote in shell input.");
    if (tokenStarted) words.push_back(current);
    return words;
}

void runShell(taskctl::client::ClientConnection& connection) {
    std::string line;
    while (true) {
        std::cout << "taskctl> " << std::flush;
        if (!std::getline(std::cin, line)) {
            try {
                (void)connection.call(taskctl::protocol::Command::QUIT);
            } catch (...) {
                // EOF already ends the local shell; the socket will close too.
            }
            break;
        }

        try {
            const std::vector<std::string> words = tokenizeShellLine(line);
            if (!executeCommand(connection, words)) break;
        } catch (const std::exception& exception) {
            std::cerr << "taskctl: " << exception.what() << '\n';
        }
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const Options options = parseOptions(argc, argv);
        if (options.showHelp) {
            printHelp();
            return 0;
        }
        if (options.command == "shell" && !options.commandArguments.empty()) {
            throw std::invalid_argument("The shell command takes no arguments.");
        }

        std::string token = loadToken(options);
        taskctl::client::ClientConnection connection(
            options.serverAddress, options.timeoutMs, options.maxPayload, token,
            options.debug);
        if (options.command == "shell") {
            runShell(connection);
            return 0;
        }
        std::vector<std::string> words;
        words.reserve(options.commandArguments.size() + 1);
        words.push_back(options.command);
        words.insert(words.end(), options.commandArguments.begin(),
                     options.commandArguments.end());
        if (!executeCommand(connection, words)) return 0;
        return 0;
    } catch (const taskctl::client::RemoteError& exception) {
        std::cerr << "taskctl: server rejected the request: " << exception.what()
                  << '\n';
        return 1;
    } catch (const std::exception& exception) {
        std::cerr << "taskctl: " << exception.what() << '\n';
        return 1;
    }
}
