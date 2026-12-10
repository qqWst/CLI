#pragma once

#include <atomic>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace std;

enum class TaskType { IO, COMPUTE, SYSTEM, NONE };

inline string typeToString(TaskType type) {
    switch (type) {
        case TaskType::IO: return "I/O";
        case TaskType::COMPUTE: return "COMPUTE";
        case TaskType::SYSTEM: return "SYSTEM";
        default: return "NONE";
    }
}

inline TaskType stringToType(const string& str) {
    if (str == "I/O" || str == "IO") return TaskType::IO;
    if (str == "COMPUTE") return TaskType::COMPUTE;
    if (str == "SYSTEM") return TaskType::SYSTEM;
    return TaskType::NONE;
}

enum class TaskStatus { QUEUED, RUNNING, COMPLETED, FAILED, CANCELLED };

inline string statusToString(TaskStatus status) {
    switch (status) {
        case TaskStatus::QUEUED: return "QUEUED";
        case TaskStatus::RUNNING: return "RUNNING";
        case TaskStatus::COMPLETED: return "COMPLETED";
        case TaskStatus::FAILED: return "FAILED";
        case TaskStatus::CANCELLED: return "CANCELLED";
        default: return "UNKNOWN";
    }
}

inline TaskStatus stringToStatus(const string& str) {
    if (str == "RUNNING") return TaskStatus::RUNNING;
    if (str == "COMPLETED") return TaskStatus::COMPLETED;
    if (str == "FAILED") return TaskStatus::FAILED;
    if (str == "CANCELLED") return TaskStatus::CANCELLED;
    return TaskStatus::QUEUED;
}

enum class TaskError { NONE, INTERNAL_ERROR };

inline string errorToString(TaskError error) {
    return error == TaskError::INTERNAL_ERROR ? "internal_error" : "NONE";
}

inline TaskError stringToError(const string& str) {
    return str == "internal_error" ? TaskError::INTERNAL_ERROR : TaskError::NONE;
}

class Task {
private:
    size_t id = 0;
    string typeName = "NONE";
    string payload;
    int priority = 0;
    TaskStatus status = TaskStatus::QUEUED;
    time_t created_at = 0;
    time_t updated_at = 0;
    TaskError error = TaskError::NONE;
    string errorMessage;

    static atomic<size_t>& idCounter() {
        static atomic<size_t> currentId{1};
        return currentId;
    }

    void updateTime() { updated_at = time(nullptr); }

    static string formatTime(time_t rawTime) {
        if (rawTime == 0) return "N/A";
        tm* timeParts = localtime(&rawTime);
        if (timeParts == nullptr) return "N/A";
        ostringstream output;
        output << put_time(timeParts, "%Y-%m-%d %H:%M:%S");
        return output.str();
    }

public:
    Task() = default;

    Task(TaskType taskType, const string& taskPayload, int taskPriority)
        : Task(typeToString(taskType), taskPayload, taskPriority) {}

    // The network protocol permits task types beyond the original enum.
    // Keep the exact name so values such as "email" survive a restart.
    Task(const string& taskType, const string& taskPayload, int taskPriority)
        : id(idCounter().fetch_add(1)), typeName(taskType), payload(taskPayload),
          priority(taskPriority), status(TaskStatus::QUEUED),
          created_at(time(nullptr)), updated_at(created_at) {}

    Task(size_t taskId, TaskType taskType, const string& taskPayload,
         int taskPriority, TaskStatus taskStatus, time_t created,
         time_t updated, TaskError taskError, const string& errorText)
        : Task(taskId, typeToString(taskType), taskPayload, taskPriority,
               taskStatus, created, updated, taskError, errorText) {}

    Task(size_t taskId, const string& taskType, const string& taskPayload,
         int taskPriority, TaskStatus taskStatus, time_t created,
         time_t updated, TaskError taskError, const string& errorText)
        : id(taskId), typeName(taskType), payload(taskPayload),
          priority(taskPriority), status(taskStatus), created_at(created),
          updated_at(updated), error(taskError), errorMessage(errorText) {}

    static size_t getNextId() { return idCounter().load(); }
    static void setNextId(size_t value) { idCounter().store(value); }

    void start() {
        if (status != TaskStatus::QUEUED) {
            throw logic_error("Старт возможен только из состояния QUEUED.");
        }
        status = TaskStatus::RUNNING;
        updateTime();
    }

    void complete() {
        if (status != TaskStatus::RUNNING) {
            throw logic_error("Завершение возможно только из состояния RUNNING.");
        }
        status = TaskStatus::COMPLETED;
        updateTime();
    }

    void cancel() {
        if (status != TaskStatus::QUEUED) {
            throw logic_error("Отмена возможна только из состояния QUEUED.");
        }
        status = TaskStatus::CANCELLED;
        updateTime();
    }

    void fail(const string& message, TaskError taskError = TaskError::INTERNAL_ERROR) {
        if (status != TaskStatus::RUNNING) {
            throw logic_error("Ошибка возможна только из состояния RUNNING.");
        }
        status = TaskStatus::FAILED;
        error = taskError;
        errorMessage = message;
        updateTime();
    }

    bool operator<(const Task& other) const {
        if (priority != other.priority) return priority < other.priority;
        return id > other.id;
    }

    size_t getId() const { return id; }
    TaskType getType() const { return stringToType(typeName); }
    const string& getTypeName() const { return typeName; }
    const string& getPayload() const { return payload; }
    int getPriority() const { return priority; }
    TaskStatus getStatus() const { return status; }
    time_t getCreatedAt() const { return created_at; }
    time_t getUpdatedAt() const { return updated_at; }
    TaskError getError() const { return error; }
    const string& getErrorMessage() const { return errorMessage; }

    friend ostream& operator<<(ostream& output, const Task& task);
};

inline ostream& operator<<(ostream& output, const Task& task) {
    output << "Задание #" << task.id << " [" << statusToString(task.status) << "]"
           << " Тип: " << task.typeName << " Приоритет: " << task.priority << "\n"
           << "Данные: " << task.payload << "\n"
           << "Создано: " << Task::formatTime(task.created_at)
           << " | Изменено: " << Task::formatTime(task.updated_at);
    if (task.status == TaskStatus::FAILED) {
        output << "\nОшибка: " << task.errorMessage;
    }
    return output;
}
