
CXX := g++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Wpedantic -pthread
TARGET := queue
SOURCE := main.cpp
TEST_TARGET := lock_test
TEST_SOURCE := lock_test.cpp

.PHONY: all run clean debug test

all: $(TARGET) $(TEST_TARGET)

$(TARGET): $(SOURCE) LockFreeQueue.hpp LockFreeQueue2.hpp LockFreeQueue3.hpp
	$(CXX) $(CXXFLAGS) $(SOURCE) -o $(TARGET)

$(TEST_TARGET): $(TEST_SOURCE) LockFreeQueue3.hpp
	$(CXX) $(CXXFLAGS) $(TEST_SOURCE) -o $(TEST_TARGET)

run: $(TARGET)
	./$(TARGET)

test: $(TEST_TARGET)
	./$(TEST_TARGET)

debug:
	$(CXX) -std=c++20 -O0 -g -Wall -Wextra -pthread $(SOURCE) -o $(TARGET)

clean:
	rm -f $(TARGET) $(TEST_TARGET)
