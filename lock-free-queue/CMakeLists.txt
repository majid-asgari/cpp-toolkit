
cmake_minimum_required(VERSION 3.20)

project(LockFreeQueue
    VERSION 1.0.0
    DESCRIPTION "Generic C++20 Lock-Free MPMC Queue"
    LANGUAGES CXX
)

# C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Find threads
find_package(Threads REQUIRED)

# Executable
add_executable(${PROJECT_NAME}
    main.cpp
    LockFreeQueue.hpp
    LockFreeQueue2.hpp
    LockFreeQueue3.hpp
)

# Unit tests
add_executable(lock_test
    lock_test.cpp
    LockFreeQueue3.hpp
)

# Benchmark: mutex + condition_variable vs LockFreeQueue3
add_executable(queue_bench
    bench_mutex_vs_lockfree.cpp
    LockFreeQueue3.hpp
)

enable_testing()
add_test(NAME lock_test COMMAND lock_test)

# Include directory
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_include_directories(lock_test PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_include_directories(queue_bench PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# Compiler features
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_20)
target_compile_features(lock_test PRIVATE cxx_std_20)
target_compile_features(queue_bench PRIVATE cxx_std_20)

# Link threads
target_link_libraries(${PROJECT_NAME} PRIVATE
    Threads::Threads
)

target_link_libraries(lock_test PRIVATE
    Threads::Threads
)

target_link_libraries(queue_bench PRIVATE
    Threads::Threads
)

# Compiler warnings
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W4)
    target_compile_options(lock_test PRIVATE /W4)
    target_compile_options(queue_bench PRIVATE /W4)
else()
    target_compile_options(${PROJECT_NAME} PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
    target_compile_options(lock_test PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
    target_compile_options(queue_bench PRIVATE
        -Wall
        -Wextra
        -Wpedantic
    )
endif()
