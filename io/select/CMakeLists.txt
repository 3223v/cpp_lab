cmake_minimum_required(VERSION 3.16)
project(cpp_lab_select VERSION 1.0.0 DESCRIPTION "I/O multiplexing with select()" LANGUAGES CXX)

# C++17 for std::optional, if constexpr, etc.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ── Platform detection ──────────────────────────────────────────────
if(WIN32)
    add_definitions(-DPLATFORM_WINDOWS)
    # Winsock2 required for select() on Windows
    set(PLATFORM_LIBS ws2_32)
else()
    add_definitions(-DPLATFORM_POSIX)
    set(PLATFORM_LIBS)
endif()

# ── Library ─────────────────────────────────────────────────────────
add_library(select_lib STATIC
    src/selector.cpp
)

target_include_directories(select_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(select_lib PUBLIC ${PLATFORM_LIBS})

# ── Examples ────────────────────────────────────────────────────────
add_executable(tcp_echo_server examples/tcp_echo_server.cpp)
target_link_libraries(tcp_echo_server PRIVATE select_lib)

# ── Tests ───────────────────────────────────────────────────────────
enable_testing()
add_executable(test_selector tests/test_selector.cpp)
target_link_libraries(test_selector PRIVATE select_lib)
add_test(NAME selector_tests COMMAND test_selector)
