#include "../src/task_manager.h"

#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

}  // namespace

int main() {
    const std::string path = "build/test-core-state.dat";
    std::remove(path.c_str());
    std::remove((path + ".tmp").c_str());
    Task::setNextId(1);

    try {
        {
            TaskManager manager(path);
            const std::string originalPayload = "line one\nline two\t\\t stays literal";
            const size_t firstId = manager.createTask("email", 70, originalPayload);
            const size_t secondId = manager.createTask("batch", 10, "lower priority");
            require(firstId == 1 && secondId == 2,
                    "task IDs should increase monotonically");

            Task next;
            require(manager.startNext(next), "expected a queued task");
            require(next.getId() == firstId, "priority queue chose the wrong task");
            manager.failTask(firstId, "mail server unavailable");
            manager.cancelTask(secondId);

            const Stats stats = manager.getStats();
            require(stats.total == 2 && stats.failed == 1 && stats.cancelled == 1,
                    "statistics did not reflect the state changes");
        }

        {
            TaskManager restored(path);
            const Task& task = restored.getTask(1);
            require(task.getTypeName() == "email",
                    "arbitrary network task type was not persisted");
            require(task.getPayload() == "line one\nline two\t\\t stays literal",
                    "escaped payload was not restored byte-for-byte");
            require(task.getStatus() == TaskStatus::FAILED,
                    "failed task state was not restored");
            require(task.getErrorMessage() == "mail server unavailable",
                    "task error was not restored");
            const size_t thirdId = restored.createTask("SYSTEM", 0, "after restart");
            require(thirdId == 3, "next ID was not restored from disk");
        }

        {
            TaskManager manager("build/path-that-does-not-exist/state.db");
            bool saveFailed = false;
            try {
                (void)manager.createTask("rollback", 1, "must not remain");
            } catch (const std::runtime_error&) {
                saveFailed = true;
            }
            require(saveFailed, "write to a missing directory should fail");
            const Stats stats = manager.getStats();
            require(stats.total == 0 && stats.queued == 0,
                    "failed CREATE did not roll back the in-memory state");
            Task next;
            require(!manager.startNext(next),
                    "failed CREATE left an item in the priority queue");

            manager.setAutoSave(false);
            const size_t queuedId = manager.createTask("rollback", 5, "queued");
            manager.setAutoSave(true);
            bool startSaveFailed = false;
            try {
                (void)manager.startNext(next);
            } catch (const std::runtime_error&) {
                startSaveFailed = true;
            }
            require(startSaveFailed &&
                        manager.getTask(queuedId).getStatus() == TaskStatus::QUEUED,
                    "failed START_NEXT did not restore the queued task");
            require(manager.getStats().queued == 1,
                    "failed START_NEXT did not restore the queue entry");
        }

        std::remove(path.c_str());
        std::remove((path + ".tmp").c_str());
        std::cout << "Core tests passed.\n";
        return 0;
    } catch (const std::exception& exception) {
        std::remove(path.c_str());
        std::remove((path + ".tmp").c_str());
        std::cerr << "Core test failed: " << exception.what() << '\n';
        return 1;
    }
}
