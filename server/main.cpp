#include "server.h"

#include <csignal>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>

namespace {

volatile std::sig_atomic_t stopRequested = 0;

void stopServer(int) { stopRequested = 1; }

struct Options {
    taskctl::server::ServerConfig server;
    std::string tokenFile;
    bool help = false;
};

std::string nextArgument(int& i, int argc, char* argv[]) {
    if (i + 1 == argc)
        throw std::invalid_argument(std::string("Missing value after ") + argv[i]);
    return argv[++i];
}

std::uint32_t number(const std::string& text, const std::string& name) {
    if (text.empty() || text[0] == '-')
        throw std::invalid_argument(name + " must be a positive number.");
    std::size_t used = 0;
    unsigned long value;
    try {
        value = std::stoul(text, &used);
    } catch (const std::exception&) {
        throw std::invalid_argument(name + " must be a number.");
    }
    if (used != text.size() || value > 0xffffffffUL)
        throw std::invalid_argument(name + " is outside the allowed range.");
    return static_cast<std::uint32_t>(value);
}

Options parseOptions(int argc, char* argv[]) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") options.help = true;
        else if (arg == "--listen") options.server.listenAddress = nextArgument(i, argc, argv);
        else if (arg == "--state") options.server.stateFile = nextArgument(i, argc, argv);
        else if (arg == "--token-file") options.tokenFile = nextArgument(i, argc, argv);
        else if (arg == "--mode") {
            const std::string mode = nextArgument(i, argc, argv);
            if (mode == "open") options.server.protectedMode = false;
            else if (mode == "protected") options.server.protectedMode = true;
            else throw std::invalid_argument("Mode must be open or protected.");
        } else if (arg == "--max-payload") {
            options.server.maxPayload = number(nextArgument(i, argc, argv), arg);
        } else if (arg == "--client-timeout-ms") {
            options.server.clientTimeoutMs = number(nextArgument(i, argc, argv), arg);
        } else if (arg == "--log-level") {
            const std::string level = nextArgument(i, argc, argv);
            if (level == "error") options.server.logLevel = taskctl::server::LogLevel::ERROR;
            else if (level == "info") options.server.logLevel = taskctl::server::LogLevel::INFO;
            else if (level == "debug") options.server.logLevel = taskctl::server::LogLevel::DEBUG;
            else throw std::invalid_argument("Log level must be error, info, or debug.");
        } else {
            throw std::invalid_argument("Unknown option: " + arg);
        }
    }

    if (!options.help) {
        if (options.server.stateFile.empty())
            throw std::invalid_argument("State file path is required.");
        if (options.server.maxPayload < 4 ||
            options.server.maxPayload > 64U * 1024U * 1024U)
            throw std::invalid_argument("Payload limit must be between 4 and 64 MiB.");
        if (options.server.clientTimeoutMs == 0)
            throw std::invalid_argument("Client timeout must be positive.");
        if (options.server.protectedMode && options.tokenFile.empty())
            throw std::invalid_argument("Protected mode requires --token-file.");
        if (!options.server.protectedMode && !options.tokenFile.empty())
            throw std::invalid_argument("Use --token-file only in protected mode.");
    }
    return options;
}

std::unordered_set<std::string> readTokens(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Could not open token file: " + path);

    std::unordered_set<std::string> tokens;
    std::string line;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] != '#') tokens.insert(line);
    }
    if (tokens.empty()) throw std::runtime_error("Token file contains no tokens.");
    return tokens;
}

void printHelp() {
    std::cout << "Usage: taskctld [--listen HOST:PORT] [--state PATH] [--mode open|protected]\n"
              << "       [--token-file PATH] [--max-payload BYTES] [--client-timeout-ms MS]\n"
              << "       [--log-level error|info|debug]\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const Options options = parseOptions(argc, argv);
        if (options.help) {
            printHelp();
            return 0;
        }
        std::signal(SIGINT, stopServer);
        std::signal(SIGTERM, stopServer);

        std::unordered_set<std::string> tokens;
        if (options.server.protectedMode) tokens = readTokens(options.tokenFile);
        taskctl::server::TcpServer server(options.server, std::move(tokens));
        server.run(stopRequested);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "taskctld: " << error.what() << '\n';
        return 1;
    }
}
