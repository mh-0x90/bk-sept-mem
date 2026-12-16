cmake_minimum_required(VERSION 3.16)
project(meridian VERSION 0.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MERIDIAN_ENABLE_SANITIZERS "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

add_library(meridian STATIC
    src/common.cpp
    src/config.cpp
    src/arena.cpp
    src/slab_cache.cpp
    src/ring_buffer.cpp
    src/varint.cpp
    src/wire_format.cpp
    src/codec.cpp
    src/radix_router.cpp
    src/hash_index.cpp
    src/storage_engine.cpp
    src/wal_journal.cpp
    src/timeseries.cpp
    src/query_filter.cpp
    src/multipart.cpp
    src/snapshot.cpp
    src/session.cpp
    src/broker.cpp
)

target_include_directories(meridian PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(meridian PRIVATE -Wall -Wextra -Wpedantic)

add_executable(meridian-cli tools/meridian_cli.cpp)
target_link_libraries(meridian-cli PRIVATE meridian)
target_compile_options(meridian-cli PRIVATE -Wall -Wextra -Wpedantic)

add_executable(meridian-tests
    tests/test_main.cpp
    tests/test_memory.cpp
    tests/test_wire_codec.cpp
    tests/test_storage_wal.cpp
    tests/test_broker_session.cpp
)
target_include_directories(meridian-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_link_libraries(meridian-tests PRIVATE meridian)
target_compile_options(meridian-tests PRIVATE -Wall -Wextra -Wpedantic)

if(MERIDIAN_ENABLE_SANITIZERS)
    foreach(tgt meridian meridian-cli meridian-tests)
        target_compile_options(${tgt} PRIVATE -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${tgt} PRIVATE -fsanitize=address,undefined)
    endforeach()
endif()

enable_testing()
add_test(NAME meridian_unit_suite COMMAND meridian-tests)
