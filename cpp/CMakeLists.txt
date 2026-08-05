cmake_minimum_required(VERSION 3.25)

project(ydb-sdk-compare LANGUAGES C CXX)

include(FetchContent)

set(HDR_HISTOGRAM_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(HDR_HISTOGRAM_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(HDR_LOG_REQUIRED DISABLED CACHE STRING "" FORCE)

FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    SYSTEM
)

FetchContent_Declare(
    hdr_histogram
    URL https://github.com/HdrHistogram/HdrHistogram_c/archive/8dcce8f68512fca460b171bccc3a5afce0048779.tar.gz
    URL_HASH SHA256=295d26edcb164134a6a40a4b0db4fadd25673aa7abc39471b882cbfb5e31d999
    SYSTEM
)

FetchContent_Declare(
    ydb_cpp_sdk
    GIT_REPOSITORY https://github.com/ydb-platform/ydb-cpp-sdk.git
    GIT_TAG v3.21.0
    GIT_SHALLOW TRUE
    BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/ydb-cpp-sdk"
    GIT_SUBMODULES
        third_party/FastLZ
        third_party/aklomp-base64
        third_party/api-common-protos
        third_party/jwt-cpp
    GIT_SUBMODULES_RECURSE FALSE
    SYSTEM
)

FetchContent_MakeAvailable(
    nlohmann_json
    hdr_histogram
    ydb_cpp_sdk
)

# YDB SDK 3.21.0 uses syscall(2) without including its glibc declaration.
target_compile_definitions(contrib-libs-libc_compat PRIVATE _GNU_SOURCE)
target_compile_options(contrib-libs-libc_compat PRIVATE -include unistd.h)

add_executable(ydb-sdk-compare
    src/main.cpp
    src/core/driver.cpp
    src/core/metrics.cpp
    src/core/payload.cpp
    src/core/query_client.cpp
    src/core/result.cpp
    src/core/scenario.cpp
    src/core/schedule.cpp
    src/core/status.cpp
    src/core/table_fixture.cpp
    src/core/topic_fixture.cpp
    src/query/benchmark.cpp
    src/query/worker.cpp
    src/query_tx/benchmark.cpp
    src/query_tx/payload.cpp
    src/query_tx/worker.cpp
    src/topic/benchmark.cpp
    src/topic/reader.cpp
    src/topic/reader_worker.cpp
    src/topic/writer.cpp
    src/topic/writer_worker.cpp
)

target_include_directories(ydb-sdk-compare PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_features(ydb-sdk-compare PRIVATE cxx_std_20)
set_target_properties(ydb-sdk-compare PROPERTIES CXX_EXTENSIONS OFF)

set(SDK_COMPARE_SANITIZERS "" CACHE STRING "Sanitizers for the benchmark target")

target_compile_options(ydb-sdk-compare PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror
)

# GCC diagnoses two constructs in YDB SDK 3.21.0 headers. Keep them visible
# without letting third-party warnings defeat -Werror for the benchmark itself.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(ydb-sdk-compare PRIVATE
        -Wno-error=changes-meaning
        -Wno-error=redundant-move
    )
endif()

if(SDK_COMPARE_SANITIZERS)
    target_compile_options(ydb-sdk-compare PRIVATE
        "-fsanitize=${SDK_COMPARE_SANITIZERS}"
        -fno-omit-frame-pointer
    )
    target_link_options(ydb-sdk-compare PRIVATE
        "-fsanitize=${SDK_COMPARE_SANITIZERS}"
    )
endif()

target_link_libraries(ydb-sdk-compare PRIVATE
    YDB-CPP-SDK::Helpers
    YDB-CPP-SDK::Query
    YDB-CPP-SDK::Topic
    hdr_histogram_static
    nlohmann_json::nlohmann_json
)
