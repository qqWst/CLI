#include <gtest/gtest.h>
#include <fstream>
#include <cstdio>
#include <string>
#include <stdexcept>
#include "task_manager.h"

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

TEST_F(TaskManagerTest, CreateAndGetTask) {
    TaskManager tm(testFile);
    size_t id = tm.createTask(TaskType::COMPUTE, 10, "matrix_mult");

    EXPECT_EQ(id, 1);

    const Task& t = tm.getTask(id);
    EXPECT_EQ(t.getId(), 1);
    EXPECT_EQ(t.getType(), TaskType::COMPUTE);
    EXPECT_EQ(t.getPriority(), 10);
    EXPECT_EQ(t.getPayload(), "matrix_mult");
    EXPECT_EQ(t.getStatus(), TaskStatus::QUEUED);
}

TEST_F(TaskManagerTest, GetNonExistentTaskThrowsException) {
    TaskManager tm(testFile);
    EXPECT_THROW(tm.getTask(999), std::out_of_range);
}

TEST_F(TaskManagerTest, PriorityOrderAndTieBreaking) {
    TaskManager tm(testFile);

    tm.createTask(TaskType::IO, 5, "task1");
    tm.createTask(TaskType::SYSTEM, 10, "task2");
    tm.createTask(TaskType::COMPUTE, 5, "task3");

    Task out;

    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), 2);
    EXPECT_EQ(out.getStatus(), TaskStatus::RUNNING);

    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), 1);

    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), 3);

    EXPECT_FALSE(tm.startNext(out));
}

TEST_F(TaskManagerTest, TaskLifecycleComplete) {
    TaskManager tm(testFile);
    size_t id = tm.createTask(TaskType::IO, 1, "test");

    Task out;
    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(tm.getTask(id).getStatus(), TaskStatus::RUNNING);

    tm.completeTask(id);
    EXPECT_EQ(tm.getTask(id).getStatus(), TaskStatus::COMPLETED);

    EXPECT_THROW(tm.completeTask(id), std::logic_error);
}

TEST_F(TaskManagerTest, TaskLifecycleFail) {
    TaskManager tm(testFile);
    size_t id = tm.createTask(TaskType::IO, 1, "test");

    Task out;
    ASSERT_TRUE(tm.startNext(out));

    tm.failTask(id, "Disk failure");
    const Task& t = tm.getTask(id);
    EXPECT_EQ(t.getStatus(), TaskStatus::FAILED);
    EXPECT_EQ(t.getErrorMessage(), "Disk failure");
}

TEST_F(TaskManagerTest, CancelQueuedTask) {
    TaskManager tm(testFile);
    size_t id = tm.createTask(TaskType::IO, 1, "test");

    tm.cancelTask(id);
    EXPECT_EQ(tm.getTask(id).getStatus(), TaskStatus::CANCELLED);

    EXPECT_THROW(tm.cancelTask(id), std::logic_error);

    Task out;
    EXPECT_FALSE(tm.startNext(out));
}

TEST_F(TaskManagerTest, LazyPurgeCancelledTaskFromQueue) {
    TaskManager tm(testFile);

    size_t idHigh = tm.createTask(TaskType::SYSTEM, 100, "high_prio");
    size_t idLow = tm.createTask(TaskType::SYSTEM, 10, "low_prio");

    tm.cancelTask(idHigh);

    Task out;
    ASSERT_TRUE(tm.startNext(out));
    EXPECT_EQ(out.getId(), idLow);
}

TEST_F(TaskManagerTest, ListTasksOrderingAndFiltering) {
    TaskManager tm(testFile);
    tm.createTask(TaskType::IO, 1, "t1");
    tm.createTask(TaskType::IO, 2, "t2");
    tm.createTask(TaskType::IO, 3, "t3");

    Task out;
    ASSERT_TRUE(tm.startNext(out));

    auto all = tm.listTasks(false);
    ASSERT_EQ(all.size(), 3);
    EXPECT_EQ(all.get(0).getId(), 1);
    EXPECT_EQ(all.get(1).getId(), 2);
    EXPECT_EQ(all.get(2).getId(), 3);

    auto queuedOnly = tm.listTasks(true, TaskStatus::QUEUED);
    ASSERT_EQ(queuedOnly.size(), 2);
    EXPECT_EQ(queuedOnly.get(0).getId(), 1);
    EXPECT_EQ(queuedOnly.get(1).getId(), 2);
}

TEST_F(TaskManagerTest, StatsCalculation) {
    TaskManager tm(testFile);
    tm.createTask(TaskType::IO, 5, "t1");
    tm.createTask(TaskType::IO, 10, "t2");

    Task out;
    ASSERT_TRUE(tm.startNext(out));

    Stats st = tm.getStats();
    EXPECT_EQ(st.total, 2);
    EXPECT_EQ(st.running, 1);
    EXPECT_EQ(st.queued, 1);
    EXPECT_EQ(st.queueSize, 1);
    EXPECT_TRUE(st.hasWaiting);
    EXPECT_EQ(st.maxPriority, 5);
}

TEST_F(TaskManagerTest, PersistenceAcrossRestarts) {
    {
        TaskManager tm(testFile);
        size_t id1 = tm.createTask(TaskType::COMPUTE, 42, "payload_with_\t_tab");
        tm.createTask(TaskType::IO, 10, "to_stay_queued");

        Task out;
        ASSERT_TRUE(tm.startNext(out));
        EXPECT_EQ(out.getId(), id1);
        tm.completeTask(id1);
    }

    {
        TaskManager tm2(testFile);
        Stats st = tm2.getStats();

        EXPECT_EQ(st.total, 2);
        EXPECT_EQ(st.completed, 1);
        EXPECT_EQ(st.queued, 1);

        const Task& t1 = tm2.getTask(1);
        EXPECT_EQ(t1.getPayload(), "payload_with_\t_tab");
        EXPECT_EQ(t1.getStatus(), TaskStatus::COMPLETED);

        size_t nextId = tm2.createTask(TaskType::SYSTEM, 1, "next_task");
        EXPECT_EQ(nextId, 3);
    }
}

TEST_F(TaskManagerTest, DetectCorruptedFileHeader) {
    ofstream out(testFile);
    out << "INVALID_HEADER_V99 1 0\n";
    out.close();

    EXPECT_THROW(TaskManager tm(testFile), std::runtime_error);
}

TEST_F(TaskManagerTest, DetectTruncatedFile) {
    ofstream out(testFile);
    out << "TASKCTL_V1 3 2\n";
    out.close();

    EXPECT_THROW(TaskManager tm(testFile), std::runtime_error);
}