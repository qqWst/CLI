#include <gtest/gtest.h>
#include <fstream>
#include <cstdio>
#include <string>
#include <stdexcept>
#include <sstream>

#include "../src/structs/queue.h"
#include "../src/structs/array.h"
#include "../src/structs/hash_table.h"
#include "../src/structs/queue.h"
#include "../src/task_manager.h"

using namespace std;

class TaskManagerTest : public ::testing::Test {
protected:
    const string testFile = "test_tasks.dat";

    void SetUp() override {
        std::remove(testFile.c_str());
        std::remove((testFile + ".tmp").c_str());
        Task::setNextId(1);
    }

    void TearDown() override {
        std::remove(testFile.c_str());
        std::remove((testFile + ".tmp").c_str());
    }
};

TEST_F(TaskManagerTest, TaskStateTransitionsAndExceptions) {
    Task t(TaskType::IO, "read_payload", 1);
    EXPECT_EQ(t.getStatus(), TaskStatus::QUEUED);
    EXPECT_EQ(t.getPayload(), "read_payload");
    EXPECT_EQ(t.getPriority(), 1);

    EXPECT_THROW(t.complete(), logic_error);
    EXPECT_THROW(t.fail("err"), logic_error);

    t.start();
    EXPECT_EQ(t.getStatus(), TaskStatus::RUNNING);
    EXPECT_THROW(t.start(), logic_error);
    EXPECT_THROW(t.cancel(), logic_error);

    t.fail("Disk I/O error");
    EXPECT_EQ(t.getStatus(), TaskStatus::FAILED);
    EXPECT_EQ(t.getErrorMessage(), "Disk I/O error");

    EXPECT_THROW(t.start(), logic_error);
    EXPECT_THROW(t.complete(), logic_error);
}

TEST_F(TaskManagerTest, TaskStringConvertersAndOutput) {
    EXPECT_EQ(typeToString(TaskType::IO), "I/O");
    EXPECT_EQ(typeToString(TaskType::COMPUTE), "COMPUTE");
    EXPECT_EQ(typeToString(TaskType::SYSTEM), "SYSTEM");
    EXPECT_EQ(typeToString(TaskType::NONE), "NONE");

    EXPECT_EQ(stringToType("I/O"), TaskType::IO);
    EXPECT_EQ(stringToType("IO"), TaskType::IO);
    EXPECT_EQ(stringToType("COMPUTE"), TaskType::COMPUTE);
    EXPECT_EQ(stringToType("SYSTEM"), TaskType::SYSTEM);
    EXPECT_EQ(stringToType("UNKNOWN"), TaskType::NONE);

    EXPECT_EQ(stringToStatus("RUNNING"), TaskStatus::RUNNING);
    EXPECT_EQ(stringToStatus("COMPLETED"), TaskStatus::COMPLETED);
    EXPECT_EQ(stringToStatus("FAILED"), TaskStatus::FAILED);
    EXPECT_EQ(stringToStatus("CANCELLED"), TaskStatus::CANCELLED);
    EXPECT_EQ(stringToStatus("OTHER"), TaskStatus::QUEUED);

    EXPECT_EQ(errorToString(TaskError::INTERNAL_ERROR), "internal_error");
    EXPECT_EQ(errorToString(TaskError::NONE), "NONE");
    EXPECT_EQ(stringToError("internal_error"), TaskError::INTERNAL_ERROR);
    EXPECT_EQ(stringToError("other"), TaskError::NONE);

    Task t1(TaskType::SYSTEM, "cmd", 5);
    ostringstream oss1;
    oss1 << t1;
    EXPECT_FALSE(oss1.str().empty());

    t1.start();
    t1.fail("Fatal crash");
    ostringstream oss2;
    oss2 << t1;
    EXPECT_NE(oss2.str().find("Fatal crash"), string::npos);
}

TEST_F(TaskManagerTest, TaskComparisonOperator) {
    Task lowPrio(TaskType::IO, "low", 5);
    Task highPrio(TaskType::IO, "high", 10);
    Task samePrioLate(TaskType::IO, "same", 5);

    EXPECT_TRUE(lowPrio < highPrio);
    EXPECT_FALSE(highPrio < lowPrio);
    EXPECT_TRUE(samePrioLate < lowPrio);
}

TEST_F(TaskManagerTest, CreateAndGetTask) {
    TaskManager tm(testFile);
    size_t id = tm.createTask(TaskType::COMPUTE, 10, "matrix");
    EXPECT_EQ(id, 1);

    const Task& t = tm.getTask(id);
    EXPECT_EQ(t.getId(), 1);
    EXPECT_EQ(t.getType(), TaskType::COMPUTE);
    EXPECT_EQ(t.getPriority(), 10);
    EXPECT_EQ(t.getStatus(), TaskStatus::QUEUED);

    EXPECT_THROW(tm.getTask(999), out_of_range);
}

TEST_F(TaskManagerTest, PriorityOrderAndTieBreaking) {
    TaskManager tm(testFile);
    tm.createTask(TaskType::IO, 5, "low_1");
    tm.createTask(TaskType::SYSTEM, 20, "high");
    tm.createTask(TaskType::COMPUTE, 5, "low_2");

    Task out;

    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), 2);

    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), 1);

    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), 3);

    EXPECT_FALSE(tm.startNext(out));
}

TEST_F(TaskManagerTest, CompleteFailCancelOperations) {
    TaskManager tm(testFile);
    size_t id1 = tm.createTask(TaskType::IO, 1, "task1");
    size_t id2 = tm.createTask(TaskType::IO, 2, "task2");
    size_t id3 = tm.createTask(TaskType::IO, 3, "task3");

    tm.cancelTask(id1);
    EXPECT_EQ(tm.getTask(id1).getStatus(), TaskStatus::CANCELLED);
    EXPECT_THROW(tm.cancelTask(id1), logic_error);
    EXPECT_THROW(tm.cancelTask(999), out_of_range);

    Task out;
    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), id3);
    tm.completeTask(id3);
    EXPECT_EQ(tm.getTask(id3).getStatus(), TaskStatus::COMPLETED);
    EXPECT_THROW(tm.completeTask(id3), logic_error);
    EXPECT_THROW(tm.completeTask(999), out_of_range);

    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), id2);
    tm.failTask(id2, "Fatal connection reset");
    EXPECT_EQ(tm.getTask(id2).getStatus(), TaskStatus::FAILED);
    EXPECT_EQ(tm.getTask(id2).getErrorMessage(), "Fatal connection reset");
    EXPECT_THROW(tm.failTask(id2, "another"), logic_error);
    EXPECT_THROW(tm.failTask(999, "err"), out_of_range);
}

TEST_F(TaskManagerTest, LazyPurgeCancelledFromQueue) {
    TaskManager tm(testFile);
    size_t idHigh = tm.createTask(TaskType::SYSTEM, 100, "high");
    size_t idLow = tm.createTask(TaskType::SYSTEM, 1, "low");

    tm.cancelTask(idHigh);

    Task out;
    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), idLow);
}

TEST_F(TaskManagerTest, ListTasksOrderingAndFilter) {
    TaskManager tm(testFile);
    tm.createTask(TaskType::IO, 1, "t1");
    tm.createTask(TaskType::IO, 2, "t2");

    auto list = tm.listTasks(false);
    ASSERT_EQ(list.size(), 2);
    EXPECT_EQ(list.get(0).getId(), 1);
    EXPECT_EQ(list.get(1).getId(), 2);

    Task out;
    tm.startNext(out);
    auto queuedOnly = tm.listTasks(true, TaskStatus::QUEUED);
    ASSERT_EQ(queuedOnly.size(), 1);
    EXPECT_EQ(queuedOnly.get(0).getId(), 1);
}

TEST_F(TaskManagerTest, StatsCalculation) {
    TaskManager tm(testFile);
    tm.createTask(TaskType::IO, 10, "t1");
    tm.createTask(TaskType::IO, 20, "t2");

    Task out;
    tm.startNext(out);

    Stats s = tm.getStats();
    EXPECT_EQ(s.total, 2);
    EXPECT_EQ(s.running, 1);
    EXPECT_EQ(s.queued, 1);
    EXPECT_EQ(s.queueSize, 1);
    EXPECT_TRUE(s.hasWaiting);
    EXPECT_EQ(s.maxPriority, 10);
}

TEST_F(TaskManagerTest, PersistenceAndEscaping) {
    {
        TaskManager tm(testFile);
        tm.createTask(TaskType::COMPUTE, 15, "line1\nline2\twith\ttabs");
        size_t id2 = tm.createTask(TaskType::IO, 5, "simple");
        
        Task out;
        tm.startNext(out);
        tm.completeTask(out.getId());
    }

    {
        TaskManager tm2(testFile);
        Stats s = tm2.getStats();
        EXPECT_EQ(s.total, 2);
        EXPECT_EQ(s.completed, 1);
        EXPECT_EQ(s.queued, 1);

        const Task& t1 = tm2.getTask(1);
        EXPECT_EQ(t1.getPayload(), "line1\nline2\twith\ttabs");

        size_t id3 = tm2.createTask(TaskType::SYSTEM, 1, "new_task");
        EXPECT_EQ(id3, 3);
    }
}

TEST_F(TaskManagerTest, CorruptedFileDetection) {
    {
        ofstream out(testFile);
        out << "UNKNOWN_VER 1 0\n";
    }
    EXPECT_THROW(TaskManager tm(testFile), runtime_error);

    {
        ofstream out(testFile);
        out << "TASKCTL_V1 5 10\n";
    }
    EXPECT_THROW(TaskManager tm(testFile), runtime_error);

    {
        ofstream out(testFile);
        out << "TASKCTL_V1 2 1\n";
        out << "1\tONLY_ONE_COLUMN\n";
    }
    EXPECT_THROW(TaskManager tm(testFile), runtime_error);

    {
        ofstream out(testFile);
        out << "TASKCTL_V1 2 1\n";
        out << "INVALID_ID\tIO\t1\tQUEUED\t100\t100\t0\tpayload\t\n";
    }
    EXPECT_THROW(TaskManager tm(testFile), runtime_error);
}

TEST_F(TaskManagerTest, ArrayOperations) {
    Array<int> arr;
    EXPECT_EQ(arr.size(), 0);

    for (int i = 0; i < 10; ++i) arr.push_back(i * 10);
    EXPECT_EQ(arr.size(), 10);
    EXPECT_EQ(arr.get(3), 30);

    arr.set(3, 999);
    EXPECT_EQ(arr.get(3), 999);

    arr.deleteByIndex(3);
    EXPECT_EQ(arr.size(), 9);
    EXPECT_EQ(arr.get(3), 40);

    EXPECT_THROW(arr.get(100), out_of_range);
    EXPECT_THROW(arr.set(100, 0), out_of_range);
    EXPECT_THROW(arr.deleteByIndex(100), out_of_range);

    Array<int> copy = arr;
    EXPECT_EQ(copy.size(), arr.size());
    EXPECT_EQ(copy.get(0), arr.get(0));

    Array<int> assigned;
    assigned = copy;
    EXPECT_EQ(assigned.size(), copy.size());
}

TEST_F(TaskManagerTest, HashTableOperationsAndRehash) {
    HashTable<size_t, string> ht(4);

    for (size_t i = 1; i <= 20; ++i) {
        ht.insert(i, "val_" + to_string(i));
    }

    EXPECT_TRUE(ht.contains(5));
    EXPECT_EQ(ht.get(5), "val_5");
    EXPECT_FALSE(ht.contains(999));
    EXPECT_THROW(ht.get(999), out_of_range);

    ht.insert(5, "updated");
    EXPECT_EQ(ht.get(5), "updated");

    HashTable<size_t, string> htCopy = ht;
    EXPECT_EQ(htCopy.get(5), "updated");
}

TEST_F(TaskManagerTest, PriorityQueueExceptions) {
    PriorityQueue<Task> pq;
    EXPECT_TRUE(pq.empty());
    EXPECT_THROW(pq.pop(), out_of_range);
    EXPECT_THROW(pq.nextTask(), out_of_range);
}