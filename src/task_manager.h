#pragma once
#include <fstream>
#include <sstream>
#include <cstdio>
#include "structs/array.h"
#include "structs/hash_table.h"
#include "structs/queue.h"
#include "structs/task.h"

using namespace std;

struct Stats {
    size_t total = 0, queued = 0, running = 0, completed = 0, failed = 0, cancelled = 0;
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
            size_t pos = index.get(queue.nextTask().getId());
            if (storage.get(pos).getStatus() != TaskStatus::QUEUED) {
                queue.pop();
            } else {
                break;
            }
        }
    }

    size_t getPos(size_t id) const {
        if (!index.contains(id)) throw out_of_range("Задание #" + to_string(id) + " не найдено.");
        return index.get(id);
    }

    template <typename Func>
    void updateTask(size_t id, Func action) {
        size_t pos = getPos(id);
        Task t = storage.get(pos);
        action(t);
        storage.set(pos, t);
        save();
    }

    static string escape(const string& s) {
        string res;
        for (char c : s) {
            if (c == '\t') res += "\\t";
            else if (c == '\n') res += "\\n";
            else res += c;
        }
        return res;
    }

    static string unescape(const string& s) {
        string res;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                if (s[i + 1] == 't') { res += '\t'; ++i; continue; }
                if (s[i + 1] == 'n') { res += '\n'; ++i; continue; }
            }
            res += s[i];
        }
        return res;
    }

public:
    explicit TaskManager(const string& filePath) : dataFilePath(filePath) {
        load();
    }

    void load() {
        ifstream in(dataFilePath);
        if (!in.is_open()) return;

        string header, line;
        size_t nextId = 1, count = 0;
        if (!(in >> header >> nextId >> count) || header != "TASKCTL_V1") {
            throw runtime_error("Файл поврежден или имеет неверную версию формата.");
        }
        getline(in, line);

        try {
            for (size_t i = 0; i < count; ++i) {
                if (!getline(in, line)) throw runtime_error("Неожиданный конец файла.");
                stringstream ss(line);
                string id, type, prio, st, cr, up, err, payload, errMsg;

                if (!getline(ss, id, '\t') || !getline(ss, type, '\t') ||
                    !getline(ss, prio, '\t') || !getline(ss, st, '\t') ||
                    !getline(ss, cr, '\t') || !getline(ss, up, '\t') ||
                    !getline(ss, err, '\t') || !getline(ss, payload, '\t')) {
                    throw runtime_error("Нарушена структура записи.");
                }
                getline(ss, errMsg, '\t');

                Task t(stoull(id), stringToType(type), unescape(payload),
                       stoi(prio), stringToStatus(st), stoll(cr), stoll(up),
                       static_cast<TaskError>(stoi(err)), unescape(errMsg));

                index.insert(t.getId(), storage.size());
                storage.push_back(t);
                if (t.getStatus() == TaskStatus::QUEUED) queue.push(t);
            }
        } catch (...) {
            throw runtime_error("Файл данных поврежден: ошибка чтения записей.");
        }
        Task::setNextId(nextId);
    }

    void save() const {
        if (!autoSaveEnabled) return;

        string tmpPath = dataFilePath + ".tmp";
        ofstream out(tmpPath, ios::trunc);
        if (!out.is_open()) throw runtime_error("Не удалось открыть файл для записи: " + tmpPath);

        out << "TASKCTL_V1 " << Task::getNextId() << " " << storage.size() << "\n";
        for (size_t i = 0; i < storage.size(); ++i) {
            const Task& t = storage.get(i);
            out << t.getId() << "\t" << typeToString(t.getType()) << "\t"
                << t.getPriority() << "\t" << statusToString(t.getStatus()) << "\t"
                << t.getCreatedAt() << "\t" << t.getUpdatedAt() << "\t"
                << static_cast<int>(t.getError()) << "\t"
                << escape(t.getPayload()) << "\t" << escape(t.getErrorMessage()) << "\n";
        }
        out.close();

        std::remove(dataFilePath.c_str());
        if (std::rename(tmpPath.c_str(), dataFilePath.c_str()) != 0) {
            throw runtime_error("Ошибка при атомарном переименовании файла.");
        }
    }

    size_t createTask(TaskType type, int priority, const string& payload) {
        Task t(type, payload, priority);
        index.insert(t.getId(), storage.size());
        storage.push_back(t);
        queue.push(t);
        save();
        return t.getId();
    }

    const Task& getTask(size_t id) const {
        return storage.get(getPos(id));
    }

    Array<Task> listTasks(bool filter = false, TaskStatus status = TaskStatus::QUEUED) const {
        Array<Task> result;
        for (size_t i = 0; i < storage.size(); ++i) {
            const Task& t = storage.get(i);
            if (!filter || t.getStatus() == status) result.push_back(t);
        }
        return result;
    }

    bool startNext(Task& outTask) {
        cleanStaleQueueTop();
        if (queue.empty()) return false;

        size_t pos = index.get(queue.pop().getId());
        Task t = storage.get(pos);
        t.start();
        storage.set(pos, t);
        save();
        outTask = t;
        return true;
    }

    void completeTask(size_t id) {
        updateTask(id, [](Task& t) { t.complete(); });
    }

    void failTask(size_t id, const string& errorText) {
        updateTask(id, [&](Task& t) { t.fail(errorText, stringToError(errorText)); });
    }

    void cancelTask(size_t id) {
        updateTask(id, [](Task& t) { t.cancel(); });
    }

    void setAutoSave(bool enable) { autoSaveEnabled = enable; }
    size_t getRehashCount() const { return index.getRehashCount(); }
    double getMaxLoadFactor() const { return index.getMaxLoadFactor(); }

    Stats getStats() {
        cleanStaleQueueTop();
        Stats st;
        st.total = storage.size();
        for (size_t i = 0; i < storage.size(); ++i) {
            switch (storage.get(i).getStatus()) {
                case TaskStatus::QUEUED: st.queued++; break;
                case TaskStatus::RUNNING: st.running++; break;
                case TaskStatus::COMPLETED: st.completed++; break;
                case TaskStatus::FAILED: st.failed++; break;
                case TaskStatus::CANCELLED: st.cancelled++; break;
            }
        }
        st.queueSize = st.queued;
        if (!queue.empty()) {
            st.hasWaiting = true;
            st.maxPriority = queue.nextTask().getPriority();
        }
        return st;
    }
};