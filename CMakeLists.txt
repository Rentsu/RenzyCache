cmake_minimum_required(VERSION 3.16)
project(RenzyCache VERSION 0.7.0 LANGUAGES CXX)

find_package(Threads REQUIRED)
add_library(renzycache src/cache.cpp src/snapshot.cpp)
target_include_directories(renzycache PUBLIC include)
target_compile_features(renzycache PUBLIC cxx_std_17)
target_link_libraries(renzycache PUBLIC Threads::Threads)
set_target_properties(renzycache PROPERTIES CXX_EXTENSIONS OFF)

add_executable(renzycache_example examples/basic.cpp)
target_link_libraries(renzycache_example PRIVATE renzycache)

include(CTest)
if(BUILD_TESTING)
    add_executable(renzycache_tests tests/cache_tests.cpp)
    target_link_libraries(renzycache_tests PRIVATE renzycache)
    add_test(NAME cache_tests COMMAND renzycache_tests)
endif()

add_executable(renzycache_bench benchmarks/cache_bench.cpp)
target_link_libraries(renzycache_bench PRIVATE renzycache)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(renzycache_client net/client.cpp net/protocol.cpp)
    target_link_libraries(renzycache_client PUBLIC renzycache)
    add_executable(renzycache_server net/server.cpp net/protocol.cpp net/config.cpp net/persistence.cpp net/delta.cpp)
    target_link_libraries(renzycache_server PRIVATE renzycache)
    if(BUILD_TESTING)
        add_executable(renzycache_client_tests tests/client_tests.cpp)
        target_link_libraries(renzycache_client_tests PRIVATE renzycache_client)
        find_package(Python3 COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME network_tests COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/network_tests.py
                $<TARGET_FILE:renzycache_server> $<TARGET_FILE:renzycache_client_tests>)
            set_tests_properties(network_tests PROPERTIES TIMEOUT 35)
            add_test(NAME persistence_tests COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/persistence_tests.py
                $<TARGET_FILE:renzycache_server> $<TARGET_FILE:renzycache_client_tests>)
            set_tests_properties(persistence_tests PROPERTIES TIMEOUT 60)
            add_test(NAME wal_tests COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/wal_tests.py $<TARGET_FILE:renzycache_server>)
            set_tests_properties(wal_tests PROPERTIES TIMEOUT 60)
            add_test(NAME delta_tests COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/delta_tests.py $<TARGET_FILE:renzycache_server>)
            set_tests_properties(delta_tests PROPERTIES TIMEOUT 60)
            add_test(NAME recovery_stress COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/recovery_stress.py $<TARGET_FILE:renzycache_server>)
            set_tests_properties(recovery_stress PROPERTIES TIMEOUT 60)
        endif()
    endif()
endif()

add_executable(renzycache_churn_bench benchmarks/churn_bench.cpp)
target_link_libraries(renzycache_churn_bench PRIVATE renzycache)
