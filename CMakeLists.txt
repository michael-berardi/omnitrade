cmake_minimum_required(VERSION 3.16)
project(omnitrade VERSION 0.2.1 LANGUAGES CXX)

# Release builds: link libsodium and OpenSSL statically so binaries run without a package manager.
option(PQ_STATIC_DEPS "Link libsodium and OpenSSL statically" OFF)
if(PQ_STATIC_DEPS)
    set(OPENSSL_USE_STATIC_LIBS TRUE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(PQ_BUILD_APP "Build the cross-platform C++ desktop app if present" ON)
option(PQ_BUILD_TESTS "Build engine unit tests" ON)

if(PQ_BUILD_TESTS)
    enable_testing()
endif()

add_subdirectory(engine)

if(PQ_BUILD_APP AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt")
    add_subdirectory(app)
endif()
