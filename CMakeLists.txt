cmake_minimum_required(VERSION 3.20)
project(MiniHTTP
    VERSION 1.0.0
    DESCRIPTION "Multithreaded C++20 quantitative computing server"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(MINIHTTP_BUILD_TESTS "Build GoogleTest test suite" ON)
option(MINIHTTP_ENABLE_ASAN "Build with AddressSanitizer + UBSan" OFF)
option(MINIHTTP_ENABLE_TSAN "Build with ThreadSanitizer" OFF)

if(MINIHTTP_ENABLE_ASAN AND MINIHTTP_ENABLE_TSAN)
    message(FATAL_ERROR "ASan and TSan cannot be enabled together")
endif()

if(MINIHTTP_ENABLE_ASAN)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

if(MINIHTTP_ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=thread)
endif()

include(FetchContent)

FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG v1.14.0
    GIT_SHALLOW TRUE
)

set(JSON_BuildTests OFF CACHE INTERNAL "")
set(JSON_Install OFF CACHE INTERNAL "")
set(INSTALL_GTEST OFF CACHE INTERNAL "")
set(gtest_force_shared_crt ON CACHE INTERNAL "")

FetchContent_MakeAvailable(nlohmann_json googletest)

find_package(Threads REQUIRED)

add_library(minihttp_core STATIC
    src/server.cpp
    src/thread_pool.cpp
    src/http.cpp
    src/statistics.cpp
    src/matrix.cpp
)
target_include_directories(minihttp_core PUBLIC include)
target_link_libraries(minihttp_core
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE Threads::Threads
)
target_compile_options(minihttp_core PRIVATE -Wall -Wextra -Wpedantic)

add_executable(minihttp src/main.cpp)
target_link_libraries(minihttp PRIVATE minihttp_core Threads::Threads)
target_compile_options(minihttp PRIVATE -Wall -Wextra -Wpedantic)

if(MINIHTTP_BUILD_TESTS)
    enable_testing()
    add_executable(statistics_test tests/statistics_test.cpp)
    add_executable(matrix_test tests/matrix_test.cpp)
    add_executable(server_test tests/server_test.cpp)
    foreach(t statistics_test matrix_test server_test)
        target_link_libraries(${t} PRIVATE minihttp_core GTest::gtest_main Threads::Threads)
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic)
        add_test(NAME ${t} COMMAND ${t})
    endforeach()
endif()
