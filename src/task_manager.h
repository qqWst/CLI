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

    static string escape(const string& text) {
        string result;
        for (char c : text) {
            if (c == '\\') result += "\\\\";
            else if (c == '\t') result += "\\t";
            else if (c == '\n') result += "\\n";
            else if (c == '\r') result += "\\r";
            else result += c;
        }
        return result;
    }

    static string unescape(const string& text) {
        string result;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] != '\\' || i + 1 == text.size()) {
                result += text[i];
                continue;
            }

            const char code = text[++i];
            if (code == '\\') result += '\\';
            else if (code == 't') result += '\t';
            else if (code == 'n') result += '\n';
            else if (code == 'r') result += '\r';
            else {
                result += '\\';
                result += code;
            }
        }
        return result;
    }

    size_t position(size_t id) const {
        if (!index.contains(id))
            throw out_of_range("Задание #" + to_string(id) + " не найдено.");
        return index.get(id);
    }

    void saveUpdatedTask(size_t pos, const Task& updated) {
        const Task old = storage.get(pos);
        storage.set(pos, updated);
        try {
            save();
        } catch (...) {
            storage.set(pos, old);
            throw;
        }
    }

    void cleanQueue() {
        while (!queue.empty()) {
            const size_t pos = position(queue.nextTask().getId());
            if (storage.get(pos).getStatus() == TaskStatus::QUEUED) return;
            queue.pop();
        }
    }

public:
    explicit TaskManager(const string& path) : dataFilePath(path) { load(); }

    void load() {
        ifstream input(dataFilePath);
        if (!input) {
            error_code error;
            if (!filesystem::exists(dataFilePath, error) && !error) {
                Task::setNextId(1);
                return;
            }
            throw runtime_error("Не удалось открыть файл данных: " + dataFilePath);
        }

        string format;
        size_t nextId = 1;
        size_t count = 0;
        if (!(input >> format >> nextId >> count) || format != "TASKCTL_V1")
            throw runtime_error("Файл данных поврежден или имеет неизвестный формат.");

        string line;
        getline(input, line);  // Finish the header line.
        size_t largestId = 0;
        for (size_t i = 0; i < count; ++i) {
            if (!getline(input, line))
                throw runtime_error("Файл данных обрывается посреди списка заданий.");
            try {
                stringstream fields(line);
                string id, type, priority, status, created, updated, error;
                string payload, message;
                if (!getline(fields, id, '\t') || !getline(fields, type, '\t') ||
                    !getline(fields, priority, '\t') || !getline(fields, status, '\t') ||
                    !getline(fields, created, '\t') || !getline(fields, updated, '\t') ||
                    !getline(fields, error, '\t') || !getline(fields, payload, '\t'))
                    throw runtime_error("invalid record");
                getline(fields, message, '\t');

                const unsigned long long rawId = stoull(id);
                if (rawId == 0 || rawId > numeric_limits<size_t>::max())
                    throw runtime_error("invalid ID");
                Task task(static_cast<size_t>(rawId), unescape(type),
                          unescape(payload), stoi(priority), stringToStatus(status),
                          stoll(created), stoll(updated),
                          static_cast<TaskError>(stoi(error)), unescape(message));
                if (index.contains(task.getId())) throw runtime_error("duplicate ID");

                index.insert(task.getId(), storage.size());
                storage.push_back(task);
                if (task.getStatus() == TaskStatus::QUEUED) queue.push(task);
                largestId = max(largestId, task.getId());
            } catch (const exception&) {
                throw runtime_error("Файл данных содержит поврежденную запись.");
            }
        }

        if (nextId == 0 || nextId <= largestId)
            throw runtime_error("Файл данных содержит некорректный следующий ID.");
        Task::setNextId(nextId);
    }

    void save() const {
        if (!autoSaveEnabled) return;

        const string temporary = dataFilePath + ".tmp";
        ofstream output(temporary, ios::trunc);
        if (!output) throw runtime_error("Не удалось записать файл: " + temporary);

        output << "TASKCTL_V1 " << Task::getNextId() << ' ' << storage.size() << '\n';
        for (size_t i = 0; i < storage.size(); ++i) {
            const Task& task = storage.get(i);
            output << task.getId() << '\t' << escape(task.getTypeName()) << '\t'
                   << task.getPriority() << '\t' << statusToString(task.getStatus())
                   << '\t' << task.getCreatedAt() << '\t' << task.getUpdatedAt()
                   << '\t' << static_cast<int>(task.getError()) << '\t'
                   << escape(task.getPayload()) << '\t'
                   << escape(task.getErrorMessage()) << '\n';
        }
        output.close();
        if (!output) throw runtime_error("Не удалось завершить запись файла данных.");

        if (rename(temporary.c_str(), dataFilePath.c_str()) != 0)
            throw runtime_error("Не удалось заменить файл данных.");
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

    const Task& getTask(size_t id) const { return storage.get(position(id)); }

    Array<Task> listTasks(bool filter = false,
                          TaskStatus status = TaskStatus::QUEUED) const {
        Array<Task> result;
        for (size_t i = 0; i < storage.size(); ++i) {
            const Task& task = storage.get(i);
            if (!filter || task.getStatus() == status) result.push_back(task);
        }
        return result;
    }

    bool startNext(Task& result) {
        cleanQueue();
        if (queue.empty()) return false;

        const Task queued = queue.pop();
        const size_t pos = position(queued.getId());
        try {
            Task started = storage.get(pos);
            started.start();
            storage.set(pos, started);
            result = started;
            save();
        } catch (...) {
            storage.set(pos, queued);
            queue.push(queued);
            throw;
        }
        return true;
    }

    void completeTask(size_t id) {
        const size_t pos = position(id);
        Task task = storage.get(pos);
        task.complete();
        saveUpdatedTask(pos, task);
    }

    void failTask(size_t id, const string& message) {
        const size_t pos = position(id);
        Task task = storage.get(pos);
        task.fail(message, stringToError(message));
        saveUpdatedTask(pos, task);
    }

    void cancelTask(size_t id) {
        const size_t pos = position(id);
        Task task = storage.get(pos);
        task.cancel();
        saveUpdatedTask(pos, task);
    }

    Stats getStats() {
        cleanQueue();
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

    void setAutoSave(bool enabled) { autoSaveEnabled = enabled; }
    size_t getRehashCount() const { return index.getRehashCount(); }
    double getMaxLoadFactor() const { return index.getMaxLoadFactor(); }
};
