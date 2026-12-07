#pragma once
#include <iostream>
#include <ctime>
#include <string>
#include <stdexcept>
#include <sstream>
#include <iomanip>

using namespace std;

enum class TaskType { IO, COMPUTE, SYSTEM, NONE };

inline string typeToString(TaskType type) {
    switch(type) {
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
    switch(status) {
        case TaskStatus::QUEUED:    return "QUEUED";
        case TaskStatus::RUNNING:   return "RUNNING";
        case TaskStatus::COMPLETED: return "COMPLETED";
        case TaskStatus::FAILED:    return "FAILED";
        case TaskStatus::CANCELLED: return "CANCELLED";
        default:                    return "UNKNOWN";
    }
}

inline TaskStatus stringToStatus(const string& str) {
    if (str == "RUNNING")   return TaskStatus::RUNNING;
    if (str == "COMPLETED") return TaskStatus::COMPLETED;
    if (str == "FAILED")    return TaskStatus::FAILED;
    if (str == "CANCELLED") return TaskStatus::CANCELLED;
    return TaskStatus::QUEUED;
}

enum class TaskError { NONE, INTERNAL_ERROR };

inline string errorToString(TaskError error) {
    return (error == TaskError::INTERNAL_ERROR) ? "internal_error" : "NONE";
}

inline TaskError stringToError(const string& str) {
    if (str == "internal_error") return TaskError::INTERNAL_ERROR;
    return TaskError::NONE;
}

class Task {
private:
    size_t id = 0;
    TaskType type = TaskType::NONE;
    string payload;
    int priority = 0;
    TaskStatus status = TaskStatus::QUEUED;
    time_t created_at = 0;
    time_t updated_at = 0;
    TaskError error = TaskError::NONE;
    string errorMessage = "";

    static size_t& idCounter() {
        static size_t currentId = 1;
        return currentId;
    }

    void updateTime() { updated_at = time(nullptr); }

    static string formatTime(time_t rawTime) {
        if (rawTime == 0) return "N/A";
        tm* t = localtime(&rawTime);
        ostringstream oss;
        oss << put_time(t, "%Y-%m-%d %H:%M:%S");
        return oss.str();
    }

public:
    Task() = default;

    Task(TaskType type, const string& payload, int priority)
        : id(idCounter()++), type(type), payload(payload), priority(priority),
          status(TaskStatus::QUEUED), created_at(time(nullptr)), updated_at(created_at) {}

    Task(size_t id, TaskType type, const string& payload, int priority,
         TaskStatus status, time_t cr, time_t up, TaskError err, const string& errMsg)
        : id(id), type(type), payload(payload), priority(priority),
          status(status), created_at(cr), updated_at(up), error(err), errorMessage(errMsg) {}

    static size_t getNextId() { return idCounter(); }
    static void setNextId(size_t val) { idCounter() = val; }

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

    void fail(const string& msg, TaskError err = TaskError::INTERNAL_ERROR) {
        if (status != TaskStatus::RUNNING) 
            throw logic_error("Ошибка возможна только из состояния RUNNING.");
        status = TaskStatus::FAILED;
        error = err;
        errorMessage = msg;
        updateTime();
    }

    bool operator<(const Task& other) const {
        if (priority != other.priority) {
            return priority < other.priority;
        }
        return id > other.id;
    }

    size_t getId() const { return id; }
    TaskType getType() const { return type; }
    string getPayload() const { return payload; }
    int getPriority() const { return priority; }
    TaskStatus getStatus() const { return status; }
    time_t getCreatedAt() const { return created_at; }
    time_t getUpdatedAt() const { return updated_at; }
    TaskError getError() const { return error; }
    string getErrorMessage() const { return errorMessage; }

    friend ostream& operator<<(ostream& os, const Task& t);
};

ostream& operator<<(ostream& os, const Task& t) {
    os << "Задание #" << t.id << " [" << statusToString(t.status) << "]"
        << " Тип: " << typeToString(t.type) << " Приоритет: " << t.priority << "\n"
        << "Данные: " << t.payload << "\n"
        << "Создано: " << Task::formatTime(t.created_at) << " | Изменено: " << Task::formatTime(t.updated_at);
    if (t.status == TaskStatus::FAILED) {
        os << "\nОшибка: " << t.errorMessage;
    }
    return os;
}