#pragma once

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

#include "structs/array.h"
#include "structs/hash_table.h"
#include "structs/queue.h"
#include "structs/task.h"

using namespace std;

struct Stats {
    size_t total = 0;
    size_t queued = 0;
    size_t running = 0;
    size_t completed = 0;
    size_t failed = 0;
    size_t cancelled = 0;
    size_t queueSize = 0;
    int maxPriority = 0;
    bool hasWaiting = false;
};

class TaskManager {
private:
    Array<Task> storage;
    HashTable<size_t, size_t> index;
    PriorityQueue<Task> queue;
    string dataFilePath;
    bool autoSaveEnabled = true;

    void cleanStaleQueueTop() {
        while (!queue.empty()) {
            const size_t position = index.get(queue.nextTask().getId());
            if (storage.get(position).getStatus() != TaskStatus::QUEUED) {
                queue.pop();
            } else {
                break;
            }
        }
    }

    size_t getPos(size_t id) const {
        if (!index.contains(id)) {
            throw out_of_range("Задание #" + to_string(id) + " не найдено.");
        }
        return index.get(id);
    }

    template <typename Func>
    void updateTask(size_t id, Func action) {
        const size_t position = getPos(id);
        const Task previous = storage.get(position);
        Task updated = previous;
        action(updated);
        storage.set(position, updated);
        try {
            save();
        } catch (...) {
            storage.set(position, previous);
            throw;
        }
    }

    static string escape(const string& value) {
        string escaped;
        for (char character : value) {
            switch (character) {
                case '\\': escaped += "\\\\"; break;
                case '\t': escaped += "\\t"; break;
                case '\n': escaped += "\\n"; break;
                case '\r': escaped += "\\r"; break;
                default: escaped += character; break;
            }
        }
        return escaped;
    }

    static string unescape(const string& value) {
        string unescaped;
        for (size_t i = 0; i < value.size(); ++i) {
            if (value[i] == '\\' && i + 1 < value.size()) {
                const char next = value[i + 1];
                if (next == '\\') {
                    unescaped += '\\';
                    ++i;
                } else if (next == 't') {
                    unescaped += '\t';
                    ++i;
                } else if (next == 'n') {
                    unescaped += '\n';
                    ++i;
                } else if (next == 'r') {
                    unescaped += '\r';
                    ++i;
                } else {
                    unescaped += value[i];
                }
            } else {
                unescaped += value[i];
            }
        }
        return unescaped;
    }

public:
    explicit TaskManager(const string& filePath) : dataFilePath(filePath) {
        load();
    }

    void load() {
        ifstream input(dataFilePath);
        if (!input.is_open()) {
            error_code filesystemError;
            const bool exists = filesystem::exists(dataFilePath, filesystemError);
            if (!exists && !filesystemError) {
                Task::setNextId(1);
                return;
            }
            throw runtime_error("Не удалось открыть файл данных: " + dataFilePath);
        }

        string header;
        size_t nextId = 1;
        size_t count = 0;
        if (!(input >> header >> nextId >> count) || header != "TASKCTL_V1") {
            throw runtime_error("Файл поврежден или имеет неверную версию формата.");
        }

        string line;
        getline(input, line);
        size_t largestId = 0;
        try {
            for (size_t i = 0; i < count; ++i) {
                if (!getline(input, line)) {
                    throw runtime_error("Неожиданный конец файла.");
                }

                stringstream fields(line);
                string id;
                string type;
                string priority;
                string status;
                string createdAt;
                string updatedAt;
                string error;
                string payload;
                string errorMessage;

                if (!getline(fields, id, '\t') || !getline(fields, type, '\t') ||
                    !getline(fields, priority, '\t') ||
                    !getline(fields, status, '\t') ||
                    !getline(fields, createdAt, '\t') ||
                    !getline(fields, updatedAt, '\t') ||
                    !getline(fields, error, '\t') ||
                    !getline(fields, payload, '\t')) {
                    throw runtime_error("Нарушена структура записи.");
                }
                getline(fields, errorMessage, '\t');

                const unsigned long long parsedId = stoull(id);
                if (parsedId == 0 || parsedId > numeric_limits<size_t>::max()) {
                    throw runtime_error("ID вне допустимого диапазона.");
                }
                Task task(static_cast<size_t>(parsedId), unescape(type),
                          unescape(payload), stoi(priority),
                          stringToStatus(status), stoll(createdAt),
                          stoll(updatedAt), static_cast<TaskError>(stoi(error)),
                          unescape(errorMessage));

                if (index.contains(task.getId())) {
                    throw runtime_error("В файле повторяется ID задания.");
                }
                index.insert(task.getId(), storage.size());
                storage.push_back(task);
                largestId = max(largestId, task.getId());
                if (task.getStatus() == TaskStatus::QUEUED) queue.push(task);
            }
        } catch (const exception&) {
            throw runtime_error("Файл данных поврежден: ошибка чтения записей.");
        }

        if (nextId == 0 || nextId <= largestId) {
            throw runtime_error("Файл данных поврежден: nextId конфликтует с ID задания.");
        }
        Task::setNextId(nextId);
    }

    void save() const {
        if (!autoSaveEnabled) return;

        const string temporaryPath = dataFilePath + ".tmp";
        ofstream output(temporaryPath, ios::trunc);
        if (!output.is_open()) {
            throw runtime_error("Не удалось открыть файл для записи: " + temporaryPath);
        }

        output << "TASKCTL_V1 " << Task::getNextId() << " " << storage.size() << "\n";
        for (size_t i = 0; i < storage.size(); ++i) {
            const Task& task = storage.get(i);
            output << task.getId() << "\t" << escape(task.getTypeName()) << "\t"
                   << task.getPriority() << "\t" << statusToString(task.getStatus())
                   << "\t" << task.getCreatedAt() << "\t" << task.getUpdatedAt()
                   << "\t" << static_cast<int>(task.getError()) << "\t"
                   << escape(task.getPayload()) << "\t"
                   << escape(task.getErrorMessage()) << "\n";
        }

        output.flush();
        if (!output) {
            output.close();
            throw runtime_error("Ошибка записи файла данных: " + temporaryPath);
        }
        output.close();
        if (!output) {
            throw runtime_error("Ошибка закрытия файла данных: " + temporaryPath);
        }

        // POSIX rename replaces the destination atomically. Do not remove the
        // old file first: that would leave a window with no valid database.
        if (std::rename(temporaryPath.c_str(), dataFilePath.c_str()) != 0) {
            throw runtime_error("Ошибка при атомарном переименовании файла.");
        }
    }

    size_t createTask(TaskType type, int priority, const string& payload) {
        return createTask(typeToString(type), priority, payload);
    }

    size_t createTask(const string& type, int priority, const string& payload) {
        Task task(type, payload, priority);
        bool stored = false;
        bool queued = false;
        try {
            index.insert(task.getId(), storage.size());
            storage.push_back(task);
            stored = true;
            queue.push(task);
            queued = true;
            save();
        } catch (...) {
            if (queued) queue.removeById(task.getId());
            if (stored) storage.deleteByIndex(storage.size() - 1);
            index.erase(task.getId());
            throw;
        }
        return task.getId();
    }

    const Task& getTask(size_t id) const {
        return storage.get(getPos(id));
    }

    Array<Task> listTasks(bool filter = false,
                          TaskStatus status = TaskStatus::QUEUED) const {
        Array<Task> result;
        for (size_t i = 0; i < storage.size(); ++i) {
            const Task& task = storage.get(i);
            if (!filter || task.getStatus() == status) result.push_back(task);
        }
        return result;
    }

    bool startNext(Task& outTask) {
        cleanStaleQueueTop();
        if (queue.empty()) return false;

        const Task previous = queue.pop();
        const size_t position = index.get(previous.getId());
        try {
            Task started = storage.get(position);
            started.start();
            storage.set(position, started);
            outTask = started;
            save();
        } catch (...) {
            storage.set(position, previous);
            queue.push(previous);
            throw;
        }
        return true;
    }

    void completeTask(size_t id) {
        updateTask(id, [](Task& task) { task.complete(); });
    }

    void failTask(size_t id, const string& errorText) {
        updateTask(id, [&](Task& task) {
            task.fail(errorText, stringToError(errorText));
        });
    }

    void cancelTask(size_t id) {
        updateTask(id, [](Task& task) { task.cancel(); });
    }

    void setAutoSave(bool enable) { autoSaveEnabled = enable; }
    size_t getRehashCount() const { return index.getRehashCount(); }
    double getMaxLoadFactor() const { return index.getMaxLoadFactor(); }

    Stats getStats() {
        cleanStaleQueueTop();
        Stats stats;
        stats.total = storage.size();
        for (size_t i = 0; i < storage.size(); ++i) {
            switch (storage.get(i).getStatus()) {
                case TaskStatus::QUEUED: ++stats.queued; break;
                case TaskStatus::RUNNING: ++stats.running; break;
                case TaskStatus::COMPLETED: ++stats.completed; break;
                case TaskStatus::FAILED: ++stats.failed; break;
                case TaskStatus::CANCELLED: ++stats.cancelled; break;
            }
        }
        stats.queueSize = stats.queued;
        if (!queue.empty()) {
            stats.hasWaiting = true;
            stats.maxPriority = queue.nextTask().getPriority();
        }
        return stats;
    }
};
