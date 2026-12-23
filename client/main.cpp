#include "client.h"

#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct Options {
    std::string server = "127.0.0.1:9000";
    std::string tokenFile;
    std::string command;
    std::vector<std::string> arguments;
    std::uint32_t timeoutMs = 5000;
    std::uint32_t maxPayload = taskctl::protocol::kDefaultMaxPayload;
    bool debug = false;
    bool help = false;
};

std::string nextArgument(int& i, int argc, char* argv[]) {
    if (i + 1 == argc)
        throw std::invalid_argument(std::string("Missing value after ") + argv[i]);
    return argv[++i];
}

std::uint32_t number(const std::string& value, const std::string& name,
                     std::uint32_t maximum) {
    if (value.empty() || value[0] == '-')
        throw std::invalid_argument(name + " must be a positive number.");
    std::size_t used = 0;
    unsigned long result;
    try {
        result = std::stoul(value, &used);
    } catch (const std::exception&) {
        throw std::invalid_argument(name + " must be a number.");
    }
    if (used != value.size() || result > maximum)
        throw std::invalid_argument(name + " is outside the allowed range.");
    return static_cast<std::uint32_t>(result);
}

Options parseOptions(int argc, char* argv[]) {
    Options options;
    if (const char* value = std::getenv("TASKCTL_SERVER")) options.server = value;

    bool readingCommand = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (readingCommand) {
            options.arguments.push_back(arg);
        } else if (arg == "--help" || arg == "-h") {
            options.help = true;
        } else if (arg == "--server") {
            options.server = nextArgument(i, argc, argv);
        } else if (arg == "--token-file") {
            options.tokenFile = nextArgument(i, argc, argv);
        } else if (arg == "--timeout-ms") {
            options.timeoutMs = number(nextArgument(i, argc, argv), arg, 0xffffffffU);
        } else if (arg == "--max-payload") {
            options.maxPayload = number(nextArgument(i, argc, argv), arg,
                                        64U * 1024U * 1024U);
        } else if (arg == "--debug") {
            options.debug = true;
        } else if (arg.rfind("--", 0) == 0) {
            throw std::invalid_argument("Unknown option: " + arg);
        } else {
            options.command = arg;
            readingCommand = true;
        }
    }

    if (options.timeoutMs == 0 || options.maxPayload < 4)
        throw std::invalid_argument("Timeout must be positive and payload limit at least 4.");
    if (options.command.empty()) options.command = "shell";
    return options;
}

std::string readToken(const Options& options) {
    if (!options.tokenFile.empty()) {
        std::ifstream file(options.tokenFile);
        if (!file) throw std::runtime_error("Could not open token file.");
        std::string token;
        while (std::getline(file, token)) {
            if (!token.empty() && token.back() == '\r') token.pop_back();
            if (!token.empty() && token[0] != '#') return token;
        }
        throw std::runtime_error("Token file contains no token.");
    }
    const char* token = std::getenv("TASKCTL_TOKEN");
    return token ? token : "";
}

std::uint8_t statusCode(const std::string& text) {
    if (text == "queued" || text == "QUEUED") return 1;
    if (text == "running" || text == "RUNNING") return 2;
    if (text == "completed" || text == "COMPLETED") return 3;
    if (text == "failed" || text == "FAILED") return 4;
    if (text == "cancelled" || text == "CANCELLED") return 5;
    throw std::invalid_argument("Unknown task status: " + text);
}

void printTask(const taskctl::protocol::TaskRecord& task) {
    std::cout << "Задание #" << task.id << " ["
              << taskctl::protocol::statusName(task.status) << "]\n"
              << "  Тип: " << task.type << "\n"
              << "  Приоритет: " << static_cast<unsigned int>(task.priority) << "\n"
              << "  Данные: " << task.payload << "\n"
              << "  Создано: " << task.createdAtMs << " ms\n"
              << "  Изменено: " << task.updatedAtMs << " ms\n";
    if (!task.error.empty()) std::cout << "  Ошибка: " << task.error << '\n';
}

std::vector<std::uint8_t> idPayload(const std::string& id) {
    return taskctl::protocol::encodeTaskIdPayload(id);
}

bool runCommand(taskctl::client::ClientConnection& client,
                const std::vector<std::string>& words) {
    if (words.empty()) return true;
    using taskctl::protocol::Command;
    const std::string& command = words[0];

    if (command == "help") {
        if (words.size() != 1) throw std::invalid_argument("help takes no arguments.");
        std::cout << "ping, create, get, list, start-next, complete, fail, cancel, stats, quit\n";
        return true;
    }
    if (command == "ping") {
        if (words.size() != 1) throw std::invalid_argument("ping takes no arguments.");
        client.call(Command::PING);
        std::cout << "Сервер доступен (pong).\n";
        return true;
    }
    if (command == "quit" || command == "exit") {
        if (words.size() != 1) throw std::invalid_argument("quit takes no arguments.");
        client.call(Command::QUIT);
        return false;
    }
    if (command == "create") {
        taskctl::protocol::CreateRequest request;
        bool hasType = false, hasPriority = false, hasPayload = false;
        for (std::size_t i = 1; i + 1 < words.size(); i += 2) {
            if (words[i] == "--type") {
                request.type = words[i + 1];
                hasType = true;
            } else if (words[i] == "--priority") {
                const auto value = number(words[i + 1], "priority", 100);
                request.priority = static_cast<std::uint8_t>(value);
                hasPriority = true;
            } else if (words[i] == "--payload") {
                request.payload = words[i + 1];
                hasPayload = true;
            } else {
                throw std::invalid_argument("Unknown create option: " + words[i]);
            }
        }
        if (words.size() < 2 || (words.size() - 1) % 2 != 0 || !hasType ||
            !hasPriority || !hasPayload)
            throw std::invalid_argument(
                "Usage: create --type TYPE --priority 0..100 --payload TEXT");
        const auto reply = client.call(
            Command::CREATE,
            taskctl::protocol::encodeCreateRequestPayload(request));
        std::cout << "Создано задание #"
                  << taskctl::protocol::decodeTaskIdPayload(reply) << ".\n";
        return true;
    }
    if (command == "get" || command == "complete" || command == "cancel") {
        if (words.size() != 2) throw std::invalid_argument(command + " needs an ID.");
        Command code = Command::GET;
        if (command == "complete") code = Command::COMPLETE;
        if (command == "cancel") code = Command::CANCEL;
        const auto reply = client.call(code, idPayload(words[1]));
        printTask(taskctl::protocol::decodeTaskRecord(reply));
        return true;
    }
    if (command == "list") {
        taskctl::protocol::ListRequest filter;
        if (words.size() == 3 && words[1] == "--status") {
            filter.hasFilter = true;
            filter.status = statusCode(words[2]);
        } else if (words.size() != 1) {
            throw std::invalid_argument("Usage: list [--status STATUS]");
        }
        const auto reply = client.call(
            Command::LIST, taskctl::protocol::encodeListRequestPayload(filter));
        taskctl::protocol::Reader reader(reply, taskctl::protocol::ErrorCode::INVALID_FRAME);
        const std::uint32_t count = reader.u32();
        if (count == 0) std::cout << "Список заданий пуст.\n";
        for (std::uint32_t i = 0; i < count; ++i) {
            printTask(taskctl::protocol::readTaskRecord(reader));
        }
        reader.finish();
        return true;
    }
    if (command == "start-next") {
        if (words.size() != 1) throw std::invalid_argument("start-next takes no arguments.");
        const auto reply = client.call(Command::START_NEXT);
        printTask(taskctl::protocol::decodeTaskRecord(reply));
        return true;
    }
    if (command == "fail") {
        if (words.size() != 4 || words[2] != "--error")
            throw std::invalid_argument("Usage: fail ID --error TEXT");
        taskctl::protocol::FailRequest request{words[1], words[3]};
        const auto reply = client.call(
            Command::FAIL, taskctl::protocol::encodeFailRequestPayload(request));
        printTask(taskctl::protocol::decodeTaskRecord(reply));
        return true;
    }
    if (command == "stats") {
        if (words.size() != 1) throw std::invalid_argument("stats takes no arguments.");
        const auto stats = taskctl::protocol::decodeStats(client.call(Command::STATS));
        std::cout << "Всего: " << stats.total << "\nВ очереди: " << stats.queued
                  << "\nВыполняются: " << stats.running << "\nЗавершено: "
                  << stats.completed << "\nС ошибкой: " << stats.failed
                  << "\nОтменено: " << stats.cancelled << "\nМакс. приоритет: ";
        if (stats.hasMaxPriority) std::cout << static_cast<int>(stats.maxPriority);
        else std::cout << "нет";
        std::cout << '\n';
        return true;
    }
    throw std::invalid_argument("Unknown command: " + command);
}

std::vector<std::string> splitLine(const std::string& line) {
    std::istringstream input(line);
    std::vector<std::string> words;
    std::string word;
    while (input >> std::quoted(word)) words.push_back(word);
    if (!input.eof()) throw std::invalid_argument("Invalid quotes in command.");
    return words;
}

void printHelp() {
    std::cout << "Usage: taskctl [--server HOST:PORT] [--token-file PATH] COMMAND\n"
              << "Commands: ping, create, get, list, start-next, complete, fail, cancel, stats, shell\n"
              << "Options: --timeout-ms MS, --max-payload BYTES, --debug\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const Options options = parseOptions(argc, argv);
        if (options.help) {
            printHelp();
            return 0;
        }
        if (options.command == "shell" && !options.arguments.empty())
            throw std::invalid_argument("shell takes no arguments.");

        taskctl::client::ClientConnection client(
            options.server, options.timeoutMs, options.maxPayload,
            readToken(options), options.debug);

        if (options.command != "shell") {
            std::vector<std::string> command{options.command};
            command.insert(command.end(), options.arguments.begin(),
                           options.arguments.end());
            runCommand(client, command);
            return 0;
        }

        std::string line;
        while (std::cout << "taskctl> " && std::getline(std::cin, line)) {
            try {
                if (!runCommand(client, splitLine(line))) break;
            } catch (const std::exception& exception) {
                std::cerr << "taskctl: " << exception.what() << '\n';
            }
        }
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "taskctl: " << exception.what() << '\n';
        return 1;
    }
}
