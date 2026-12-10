CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS ?= -I.
THREAD_FLAGS ?= -pthread
BUILD_DIR ?= build
CORE_HEADERS = src/task_manager.h $(wildcard src/structs/*.h)

.PHONY: all test clean local-cli

all: $(BUILD_DIR)/taskctld $(BUILD_DIR)/taskctl

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/taskctld: server/main.cpp server/server.cpp server/command_handler.cpp codec/protocol.cpp net/socket_utils.cpp server/server.h server/command_handler.h codec/protocol.h net/socket_utils.h $(CORE_HEADERS) | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(THREAD_FLAGS) server/main.cpp server/server.cpp server/command_handler.cpp codec/protocol.cpp net/socket_utils.cpp -o $@

$(BUILD_DIR)/taskctl: client/main.cpp client/client.cpp codec/protocol.cpp net/socket_utils.cpp client/client.h codec/protocol.h net/socket_utils.h | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(THREAD_FLAGS) client/main.cpp client/client.cpp codec/protocol.cpp net/socket_utils.cpp -o $@

$(BUILD_DIR)/test_protocol: tests/test_protocol.cpp codec/protocol.cpp codec/protocol.h | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_protocol.cpp codec/protocol.cpp -o $@

$(BUILD_DIR)/test_core: tests/test_core.cpp $(CORE_HEADERS) | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test_core.cpp -o $@

test: all $(BUILD_DIR)/test_protocol $(BUILD_DIR)/test_core
	./$(BUILD_DIR)/test_protocol
	./$(BUILD_DIR)/test_core
	python3 tests/test_network.py --server ./$(BUILD_DIR)/taskctld --client ./$(BUILD_DIR)/taskctl

local-cli: | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/main.cpp -o $(BUILD_DIR)/taskctl-local

clean:
	rm -rf $(BUILD_DIR)
