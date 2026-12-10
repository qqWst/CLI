#include "server.h"

#include <charconv>
#include <csignal>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

volatile std::sig_atomic_t stopRequested = 0;

void handleSignal(int) {
    stopRequested = 1;
}

struct Options {
    taskctl::server::ServerConfig config;
    std::string tokenFile;
    bool showHelp = false;
};

std::uint32_t parseUnsigned(const std::string& text, const std::string& name) {
    if (text.empty()) {
        throw std::invalid_argument(name + " must be a positive integer.");
    }
    unsigned long long value = 0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc() || parsed.ptr != end ||
        value > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument(name + " must be an integer in range.");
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
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            options.showHelp = true;
        } else if (argument == "--listen") {
            options.config.listenAddress = requireValue(i, argc, argv, argument);
        } else if (argument == "--state" || argument == "--state-file") {
            options.config.stateFile = requireValue(i, argc, argv, argument);
        } else if (argument == "--mode") {
            const std::string mode = requireValue(i, argc, argv, argument);
            if (mode == "open") {
                options.config.protectedMode = false;
            } else if (mode == "protected") {
                options.config.protectedMode = true;
            } else {
                throw std::invalid_argument("Mode must be 'open' or 'protected'.");
            }
        } else if (argument == "--token-file") {
            options.tokenFile = requireValue(i, argc, argv, argument);
        } else if (argument == "--max-payload") {
            options.config.maxPayload =
                parseUnsigned(requireValue(i, argc, argv, argument), "--max-payload");
        } else if (argument == "--client-timeout-ms") {
            options.config.clientTimeoutMs = parseUnsigned(
                requireValue(i, argc, argv, argument), "--client-timeout-ms");
        } else if (argument == "--log-level") {
            const std::string level = requireValue(i, argc, argv, argument);
            if (level == "error") {
                options.config.logLevel = taskctl::server::LogLevel::ERROR;
            } else if (level == "info") {
                options.config.logLevel = taskctl::server::LogLevel::INFO;
            } else if (level == "debug") {
                options.config.logLevel = taskctl::server::LogLevel::DEBUG;
            } else {
                throw std::invalid_argument(
                    "Log level must be 'error', 'info', or 'debug'.");
            }
        } else {
            throw std::invalid_argument("Unknown option: " + argument);
        }
    }

    if (!options.showHelp) {
        if (options.config.stateFile.empty()) {
            throw std::invalid_argument("State file path must not be empty.");
        }
        if (options.config.maxPayload < 4U ||
            options.config.maxPayload > 64U * 1024U * 1024U) {
            throw std::invalid_argument(
                "--max-payload must be between 4 and 67108864 bytes.");
        }
        if (options.config.clientTimeoutMs == 0U) {
            throw std::invalid_argument("Client timeout must be greater than zero.");
        }
        if (options.config.protectedMode && options.tokenFile.empty()) {
            throw std::invalid_argument(
                "Protected mode requires --token-file with at least one token.");
        }
        if (!options.config.protectedMode && !options.tokenFile.empty()) {
            throw std::invalid_argument(
                "--token-file is only used with --mode protected.");
        }
    }
    return options;
}

std::unordered_set<std::string> readTokens(const std::string& path) {
    std::ifstream input(path);
    if (!input.is_open()) {
        throw std::runtime_error("Could not open token file: " + path);
    }

    std::unordered_set<std::string> tokens;
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        tokens.insert(line);
    }
    if (input.bad()) {
        throw std::runtime_error("Could not read token file: " + path);
    }
    if (tokens.empty()) {
        throw std::runtime_error(
            "Protected mode token file contains no usable tokens.");
    }
    return tokens;
}

void printHelp() {
    std::cout
        << "Usage: taskctld [options]\n"
        << "  --listen HOST:PORT          Address to listen on (default 127.0.0.1:9000)\n"
        << "  --state PATH                Practice 1 state file (default tasks.db)\n"
        << "  --mode open|protected       Authorization mode (default open)\n"
        << "  --token-file PATH           Allowed tokens, one per line (protected only)\n"
        << "  --max-payload BYTES         Maximum frame payload (default 1048576)\n"
        << "  --client-timeout-ms MS      Per-client read/write timeout (default 300000)\n"
        << "  --log-level LEVEL           error, info, or debug (default info)\n"
        << "  --help                      Show this help\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const Options options = parseOptions(argc, argv);
        if (options.showHelp) {
            printHelp();
            return 0;
        }

        struct sigaction action{};
        action.sa_handler = handleSignal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = 0;
        if (::sigaction(SIGINT, &action, nullptr) < 0 ||
            ::sigaction(SIGTERM, &action, nullptr) < 0) {
            throw std::runtime_error("Could not register shutdown handlers.");
        }

        std::unordered_set<std::string> tokens;
        if (options.config.protectedMode) tokens = readTokens(options.tokenFile);

        taskctl::server::TcpServer server(options.config, std::move(tokens));
        server.run(stopRequested);
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "taskctld: " << exception.what() << '\n';
        return 1;
    }
}
