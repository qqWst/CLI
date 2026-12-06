# Task Manager (taskctl)

Консольная утилита для управления фоновыми задачами с поддержкой приоритетов, персистентности и отложенного выполнения.

## Структура проекта
- `src/` — исходные коды (структуры данных, бизнес-логика, CLI-интерфейс).
- `tests/` — модульные и интеграционные тесты (Google Test).
- `ARCHITECTURE.md` — архитектурный обзор системы.
- `COMPLEXITY.md` — теоретический анализ вычислительной сложности.

## Сборка

Требования: компилятор с поддержкой C++17 (`g++` >= 7.0) и установленный Google Test.

```bash
# Сборка основного приложения taskctl
g++ -std=c++17 src/main.cpp -Isrc -o taskctl

# Сборка тестов
g++ -std=c++17 tests/test_task_manager.cpp -Isrc -lgtest -lgtest_main -pthread -o run_tests
```

## Пример работы

```bash
# 1. Создание задания
./taskctl --data tasks.db create --type COMPUTE --priority 10 --payload "Calculate Pi"

# 2. Получение списка ожидающих заданий
./taskctl --data tasks.db list --status QUEUED

# 3. Запуск следующего приоритетного задания (start-next)
./taskctl --data tasks.db start-next

# 4. Успешное завершение задания
./taskctl --data tasks.db complete 1

# 5. Завершение с ошибкой
./taskctl --data tasks.db fail 2 --error "Connection timeout"

# 6. Отмена задания
./taskctl --data tasks.db cancel 3

# 7. Получение общей статистики в JSON
./taskctl --data tasks.db stats --json
```

# Запуск тестов

```bash
./run_tests
```
