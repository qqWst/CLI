#include <iostream>
#include <chrono>
#include <vector>
#include <random>
#include <iomanip>
#include "../src/task_manager.h"

using namespace std;
using namespace std::chrono;

int main() {
    const size_t N = 100000;
    const string testDb = "benchmark_temp.dat";

    cout << "БЕНЧМАРК ПРОИЗВОДИТЕЛЬНОСТИ (N = " << N << ")\n";
    cout << "\n\n";

    std::remove(testDb.c_str());
    TaskManager tm(testDb);
    tm.setAutoSave(false); 
    Task::setNextId(1);

    mt19937 rng(42);
    uniform_int_distribution<int> prioDist(1, 1000);

    cout << "[1/3] Замер добавления " << N << " заданий...\n";
    vector<size_t> ids;
    ids.reserve(N);

    auto startInsert = high_resolution_clock::now();
    for (size_t i = 0; i < N; ++i) {
        int prio = prioDist(rng);
        size_t id = tm.createTask(TaskType::COMPUTE, prio, "payload_data");
        ids.push_back(id);
    }
    auto endInsert = high_resolution_clock::now();
    double insertTimeMs = duration<double, milli>(endInsert - startInsert).count();

    cout << "[2/3] Замер поиска " << N << " заданий по ID...\n";
    auto startSearch = high_resolution_clock::now();
    size_t dummyChecksum = 0;
    for (size_t id : ids) {
        const Task& t = tm.getTask(id);
        dummyChecksum += t.getPriority();
    }
    auto endSearch = high_resolution_clock::now();
    double searchTimeMs = duration<double, milli>(endSearch - startSearch).count();

    cout << "[3/3] Замер последовательного извлечения " << N << " заданий...\n";
    Task outTask;
    size_t extractedCount = 0;
    auto startExtract = high_resolution_clock::now();
    while (tm.startNext(outTask)) {
        extractedCount++;
    }
    auto endExtract = high_resolution_clock::now();
    double extractTimeMs = duration<double, milli>(endExtract - startExtract).count();

    cout << "РЕЗУЛЬТАТЫ ИЗМЕРЕНИЙ:\n";
    cout << fixed << setprecision(3);
    cout << "1. Добавление (Insert):\n";
    cout << " Общее время:               " << insertTimeMs << " мс (" << insertTimeMs / 1000.0 << " сек)\n";
    cout << " Среднее на операцию:        " << (insertTimeMs * 1000.0) / N << " мкс\n";
    cout << " Пропускная способность:     " << (N / (insertTimeMs / 1000.0)) << " оп/сек\n\n";

    cout << "2. Поиск по ID (HashTable Get):\n";
    cout << " Общее время:               " << searchTimeMs << " мс (" << searchTimeMs / 1000.0 << " сек)\n";
    cout << " Среднее на операцию:        " << (searchTimeMs * 1000.0) / N << " мкс\n";
    cout << " Пропускная способность:     " << (N / (searchTimeMs / 1000.0)) << " оп/сек\n\n";

    cout << "3. Последовательное извлечение (Queue Pop):\n";
    cout << " Извлечено элементов:        " << extractedCount << "\n";
    cout << " Общее время:               " << extractTimeMs << " мс (" << extractTimeMs / 1000.0 << " сек)\n";
    cout << " Среднее на операцию:        " << (extractTimeMs * 1000.0) / N << " мкс\n";
    cout << " Пропускная способность:     " << (N / (extractTimeMs / 1000.0)) << " оп/сек\n\n";

    cout << "4. Метрики Хеш-таблицы:\n";
    cout << " Количество расширений:      " << tm.getRehashCount() << "\n";
    cout << " Макс. Load Factor:          " << setprecision(4) << tm.getMaxLoadFactor() << " (порог: 0.75)\n";
    cout << "\n";

    std::remove(testDb.c_str());
    return 0;
}