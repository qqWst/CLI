#pragma once

#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace std;

enum class TaskType { IO, COMPUTE, SYSTEM, NONE };

enum class TaskStatus { QUEUED, RUNNING, COMPLETED, FAILED, CANCELLED };
enum class TaskError { NONE, INTERNAL_ERROR };

inline string typeToString(TaskType type) {
    switch (type) {
        case TaskType::IO: return "I/O";
        case TaskType::COMPUTE: return "COMPUTE";
        case TaskType::SYSTEM: return "SYSTEM";
        default: return "NONE";
    }
}

inline TaskType stringToType(const string& value) {
    if (value == "I/O" || value == "IO") return TaskType::IO;
    if (value == "COMPUTE") return TaskType::COMPUTE;
    if (value == "SYSTEM") return TaskType::SYSTEM;
    return TaskType::NONE;
}

inline string statusToString(TaskStatus status) {
    switch (status) {
        case TaskStatus::QUEUED: return "QUEUED";
        case TaskStatus::RUNNING: return "RUNNING";
        case TaskStatus::COMPLETED: return "COMPLETED";
        case TaskStatus::FAILED: return "FAILED";
        case TaskStatus::CANCELLED: return "CANCELLED";
    }
    return "UNKNOWN";
}

inline TaskStatus stringToStatus(const string& value) {
    if (value == "RUNNING") return TaskStatus::RUNNING;
    if (value == "COMPLETED") return TaskStatus::COMPLETED;
    if (value == "FAILED") return TaskStatus::FAILED;
    if (value == "CANCELLED") return TaskStatus::CANCELLED;
    return TaskStatus::QUEUED;
}

inline string errorToString(TaskError error) {
    return error == TaskError::INTERNAL_ERROR ? "internal_error" : "NONE";
}

inline TaskError stringToError(const string& value) {
    return value == "internal_error" ? TaskError::INTERNAL_ERROR : TaskError::NONE;
}

class Task {
private:
    size_t id = 0;
    string typeName = "NONE";
    string payload;
    int priority = 0;
    TaskStatus status = TaskStatus::QUEUED;
    time_t createdAt = 0;
    time_t updatedAt = 0;
    TaskError error = TaskError::NONE;
    string errorMessage;

    static size_t& nextId() {
        static size_t value = 1;
        return value;
    }

    void updateTime() { updatedAt = time(nullptr); }

    static string formatTime(time_t value) {
        if (value == 0) return "N/A";
        tm* parts = localtime(&value);
        if (parts == nullptr) return "N/A";
        ostringstream output;
        output << put_time(parts, "%Y-%m-%d %H:%M:%S");
        return output.str();
    }

public:
    Task() = default;

    Task(TaskType type, const string& text, int taskPriority)
        : Task(typeToString(type), text, taskPriority) {}

    // Network task types are strings (for example, "email"). Keep their
    // original names when a task is saved and loaded by the local core.
    Task(const string& type, const string& text, int taskPriority)
        : id(nextId()++), typeName(type), payload(text), priority(taskPriority),
          status(TaskStatus::QUEUED), createdAt(time(nullptr)),
          updatedAt(createdAt) {}

    Task(size_t taskId, TaskType type, const string& text, int taskPriority,
         TaskStatus taskStatus, time_t created, time_t updated,
         TaskError taskError, const string& message)
        : Task(taskId, typeToString(type), text, taskPriority, taskStatus,
               created, updated, taskError, message) {}

    Task(size_t taskId, const string& type, const string& text, int taskPriority,
         TaskStatus taskStatus, time_t created, time_t updated,
         TaskError taskError, const string& message)
        : id(taskId), typeName(type), payload(text), priority(taskPriority),
          status(taskStatus), createdAt(created), updatedAt(updated),
          error(taskError), errorMessage(message) {}

    static size_t getNextId() { return nextId(); }
    static void setNextId(size_t value) { nextId() = value; }

    void start() {
        if (status != TaskStatus::QUEUED)
            throw logic_error("Старт возможен только из состояния QUEUED.");
        status = TaskStatus::RUNNING;
        updateTime();
    }

    void complete() {
        if (status != TaskStatus::RUNNING)
            throw logic_error("Завершение возможно только из состояния RUNNING.");
        status = TaskStatus::COMPLETED;
        updateTime();
    }

    void cancel() {
        if (status != TaskStatus::QUEUED)
            throw logic_error("Отмена возможна только из состояния QUEUED.");
        status = TaskStatus::CANCELLED;
        updateTime();
    }

    void fail(const string& message, TaskError taskError = TaskError::INTERNAL_ERROR) {
        if (status != TaskStatus::RUNNING)
            throw logic_error("Ошибка возможна только из состояния RUNNING.");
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
    time_t getCreatedAt() const { return createdAt; }
    time_t getUpdatedAt() const { return updatedAt; }
    TaskError getError() const { return error; }
    const string& getErrorMessage() const { return errorMessage; }

    friend ostream& operator<<(ostream& output, const Task& task);
};

inline ostream& operator<<(ostream& output, const Task& task) {
    output << "Задание #" << task.id << " [" << statusToString(task.status) << "]"
           << " Тип: " << task.typeName << " Приоритет: " << task.priority << '\n'
           << "Данные: " << task.payload << '\n'
           << "Создано: " << Task::formatTime(task.createdAt)
           << " | Изменено: " << Task::formatTime(task.updatedAt);
    if (task.status == TaskStatus::FAILED)
        output << "\nОшибка: " << task.errorMessage;
    return output;
}
