find_package(Sodium REQUIRED)
find_package(Threads REQUIRED)

if(APPLE AND NOT OPENSSL_ROOT_DIR)
    execute_process(
        COMMAND brew --prefix openssl@3
        OUTPUT_VARIABLE _BREW_OPENSSL_PREFIX
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _BREW_OPENSSL_RC
    )
    if(_BREW_OPENSSL_RC EQUAL 0 AND EXISTS "${_BREW_OPENSSL_PREFIX}")
        set(OPENSSL_ROOT_DIR "${_BREW_OPENSSL_PREFIX}")
    endif()
endif()
find_package(OpenSSL QUIET)

add_library(pq_engine STATIC
    src/crypto.cpp
    src/dataset.cpp
    src/expr.cpp
    src/backtest.cpp
    src/trades.cpp
    src/learn.cpp
    src/api.cpp
    src/update.cpp
)

add_library(pq::engine ALIAS pq_engine)

target_include_directories(pq_engine
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_SOURCE_DIR}/third_party"
)

target_link_libraries(pq_engine
    PUBLIC
        Sodium::Sodium
        Threads::Threads
)

if(OpenSSL_FOUND)
    # httplib's class layouts change with CPPHTTPLIB_OPENSSL_SUPPORT. Every translation unit that includes httplib.h
    # (engine, CLI, desktop app, tests) must see the same definition, or the linker mixes two layouts (ODR crash).
    target_compile_definitions(pq_engine PUBLIC CPPHTTPLIB_OPENSSL_SUPPORT)
    target_link_libraries(pq_engine PUBLIC OpenSSL::SSL OpenSSL::Crypto)
endif()

if(WIN32)
    target_link_libraries(pq_engine PUBLIC ws2_32)
    target_compile_definitions(pq_engine PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(MSVC)
    target_compile_options(pq_engine PRIVATE /W4 /O2)
else()
    target_compile_options(pq_engine PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(pq cli/main.cpp)
target_link_libraries(pq PRIVATE pq_engine)
target_include_directories(pq PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(pq PROPERTIES OUTPUT_NAME omnitrade)

if(PQ_BUILD_TESTS)
    add_executable(pq_tests tests/test_engine.cpp)
    target_link_libraries(pq_tests PRIVATE pq_engine)
    target_compile_definitions(pq_tests PRIVATE
        PQ_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures"
    )
    add_test(NAME pq_tests COMMAND pq_tests)

    add_executable(test_update tests/test_update.cpp)
    target_link_libraries(test_update PRIVATE pq_engine)
    target_include_directories(test_update PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    add_test(NAME test_update COMMAND test_update)
endif()
