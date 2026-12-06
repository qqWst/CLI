#include <iostream>
#include <string>
#include <vector>
#include <stdexcept>
#include "task_manager.h"

using namespace std;

enum class CommandType {
    CREATE, GET, LIST, START_NEXT,
    COMPLETE, FAIL, CANCEL, STATS,
    UNKNOWN
};

CommandType getTypeCommand(const string& cmd) {
    if (cmd == "create") return CommandType::CREATE;
    if (cmd == "get") return CommandType::GET;
    if (cmd == "list") return CommandType::LIST;
    if (cmd == "start-next") return CommandType::START_NEXT;
    if (cmd == "complete") return CommandType::COMPLETE;
    if (cmd == "fail") return CommandType::FAIL;
    if (cmd == "cancel") return CommandType::CANCEL;
    if (cmd == "stats") return CommandType::STATS;
    else return CommandType::UNKNOWN;
}

string escapeJson(const string& s) {
    string res;
    for (char c : s) {
        if (c == '"') res += "\\\"";
        else if (c == '\\') res += "\\\\";
        else if (c == '\n') res += "\\n";
        else if (c == '\r') res += "\\r";
        else if (c == '\t') res += "\\t";
        else res += c;
    }
    return res;
}

void printTaskJson(const Task& t, const string& prefix = "") {
    cout << prefix << "{\n"
         << prefix << "  \"id\": " << t.getId() << ",\n"
         << prefix << "  \"type\": \"" << typeToString(t.getType()) << "\",\n"
         << prefix << "  \"priority\": " << t.getPriority() << ",\n"
         << prefix << "  \"status\": \"" << statusToString(t.getStatus()) << "\",\n"
         << prefix << "  \"payload\": \"" << escapeJson(t.getPayload()) << "\",\n"
         << prefix << "  \"created_at\": " << t.getCreatedAt() << ",\n"
         << prefix << "  \"updated_at\": " << t.getUpdatedAt() << ",\n"
         << prefix << "  \"error_message\": \"" << escapeJson(t.getErrorMessage()) << "\"\n"
         << prefix << "}";
}

size_t Task::nextId = 1;

int main(int argc, char* argv[]) {
    if (argc < 2) {
        cerr << "Ошибка: Не указаны параметры запуска.\n";
        cerr << "Пример: taskctl --data <path> <command> [options]\n";
        return 1;
    }

    string dataPath = "";
    string cmd = "";
    bool jsonOutput = false;
    vector<string> args;

    for (int i = 1; i < argc; ++i) {
        string arg = argv[i];
        if (arg == "--data" && i + 1 < argc) {
            dataPath = argv[++i];
        } else if (arg == "--json") {
            jsonOutput = true;
        } else if (cmd.empty() && arg.rfind("--", 0) != 0) {
            cmd = arg;
        } else {
            args.push_back(arg);
        }
    }

    if (dataPath.empty()) {
        cerr << "Ошибка: Обязательный параметр --data <path> не задан.\n";
        return 1;
    }

    if (cmd.empty()) {
        cerr << "Ошибка: Не указана команда (create, get, list, start-next, complete, fail, cancel, stats).\n";
        return 1;
    }

    try {
        CommandType command = getTypeCommand(cmd);
        TaskManager tm(dataPath);

        switch(command) {
            case CommandType::CREATE: {
                string typeStr = "NONE", payload = "";
                int priority = 0;

                for (size_t i = 0; i < args.size(); ++i) {
                    if (args[i] == "--type" && i + 1 < args.size()) typeStr = args[++i];
                    else if (args[i] == "--priority" && i + 1 < args.size()) priority = stoi(args[++i]);
                    else if (args[i] == "--payload" && i + 1 < args.size()) payload = args[++i];
                }

                size_t id = tm.createTask(stringToType(typeStr), priority, payload);

                if (jsonOutput) {
                    cout << "{\"status\":\"ok\",\"id\":" << id << "}\n";
                } else {
                    cout << "Задание #" << id << " успешно создано.\n";
                }
                break;
            }
            case CommandType::GET: {
                if (args.empty()) throw runtime_error("Не указан ID задания. Пример: get <id>");
                size_t id = stoull(args[0]);
                const Task& t = tm.getTask(id);

                if (jsonOutput) {
                    printTaskJson(t);
                    cout << "\n";
                } else {
                    cout << t << "\n";
                }
                break;
            }
            case CommandType::LIST: {
                bool filter = false;
                TaskStatus st = TaskStatus::QUEUED;

                for (size_t i = 0; i < args.size(); ++i) {
                    if (args[i] == "--status" && i + 1 < args.size()) {
                        filter = true;
                        st = stringToStatus(args[++i]);
                    }
                }

                auto list = tm.listTasks(filter, st);

                if (jsonOutput) {
                    cout << "[\n";
                    for (size_t i = 0; i < list.size(); ++i) {
                        printTaskJson(list.get(i), "  ");
                        if (i + 1 < list.size()) cout << ",";
                        cout << "\n";
                    }
                    cout << "]\n";
                } else {
                    if (list.size() == 0) {
                        cout << "Список заданий пуст.\n";
                    } else {
                        for (size_t i = 0; i < list.size(); ++i) {
                            cout << list.get(i) << "\n----------------------------------------\n";
                        }
                    }
                }
                break;
            }
            case CommandType::START_NEXT: {
                Task next;
                if (tm.startNext(next)) {
                    if (jsonOutput) {
                        printTaskJson(next);
                        cout << "\n";
                    } else {
                        cout << "Запущено задание:\n" << next << "\n";
                    }
                } else {
                    if (jsonOutput) {
                        cout << "{\"status\":\"queue_empty\"}\n";
                    } else {
                        cout << "Очередь заданий пуста.\n";
                    }
                }
                break;
            }
            case CommandType::COMPLETE: {
                if (args.empty()) throw runtime_error("Не указан ID задания. Пример: complete <id>");
                size_t id = stoull(args[0]);
                tm.completeTask(id);

                if (jsonOutput) {
                    cout << "{\"status\":\"ok\",\"action\":\"completed\",\"id\":" << id << "}\n";
                } else {
                    cout << "Задание #" << id << " успешно завершено (COMPLETED).\n";
                }
                break;
            }
            case CommandType::FAIL: {
                if (args.empty()) throw runtime_error("Не указан ID задания. Пример: fail <id> --error <text>");
                size_t id = stoull(args[0]);
                string errText = "Неизвестная ошибка";

                for (size_t i = 1; i < args.size(); ++i) {
                    if (args[i] == "--error" && i + 1 < args.size()) errText = args[++i];
                }

                tm.failTask(id, errText);

                if (jsonOutput) {
                    cout << "{\"status\":\"ok\",\"action\":\"failed\",\"id\":" << id << "}\n";
                } else {
                    cout << "Задание #" << id << " переведено в статус FAILED. Причина: " << errText << "\n";
                }
                break;
            }
            case CommandType::CANCEL: {
                if (args.empty()) throw runtime_error("Не указан ID задания. Пример: cancel <id>");
                size_t id = stoull(args[0]);
                tm.cancelTask(id);

                if (jsonOutput) {
                    cout << "{\"status\":\"ok\",\"action\":\"cancelled\",\"id\":" << id << "}\n";
                } else {
                    cout << "Задание #" << id << " отменено (CANCELLED).\n";
                }
                break;
            }
            case CommandType::STATS: {
                Stats s = tm.getStats();

                if (jsonOutput) {
                    cout << "{\n"
                        << "  \"total\": " << s.total << ",\n"
                        << "  \"queued\": " << s.queued << ",\n"
                        << "  \"running\": " << s.running << ",\n"
                        << "  \"completed\": " << s.completed << ",\n"
                        << "  \"failed\": " << s.failed << ",\n"
                        << "  \"cancelled\": " << s.cancelled << ",\n"
                        << "  \"queue_size\": " << s.queueSize << ",\n"
                        << "  \"max_priority\": " << (s.hasWaiting ? to_string(s.maxPriority) : "null") << "\n"
                        << "}\n";
                } else {
                    cout << "=== Статистика заданий ===\n"
                        << "Всего:               " << s.total << "\n"
                        << "Ожидают (QUEUED):    " << s.queued << "\n"
                        << "Выполняются (RUNNING):" << s.running << "\n"
                        << "Успешно (COMPLETED): " << s.completed << "\n"
                        << "Ошибки (FAILED):     " << s.failed << "\n"
                        << "Отменено (CANCELLED):" << s.cancelled << "\n"
                        << "Макс. приоритет в очереди: " 
                        << (s.hasWaiting ? to_string(s.maxPriority) : "нет") << "\n";
                }
                break;
            }
            default: {
                cerr << "Ошибка: Неизвестная команда '" << cmd << "'.\n";
                return 1;
            }
        }

    } catch (const exception& ex) {
        if (jsonOutput) {
            cerr << "{\"status\":\"error\",\"message\":\"" << escapeJson(ex.what()) << "\"}\n";
        } else {
            cerr << "Ошибка: " << ex.what() << "\n";
        }
        return 1;
    }

    return 0;
}