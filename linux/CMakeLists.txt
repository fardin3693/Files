# Files — Omarchy Linux architecture prototype (narrow shell slice)
# Stack: C++ + Qt6 (user decision: docs/OMARCHY-ARCHITECTURE-DECISION.md)
# Scope: tabs + omnibar + pinned sidebar + Details view + status bar.
# Not the full migration. See linux/README.md.
cmake_minimum_required(VERSION 3.16)
project(FilesLinuxPrototype VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# QFile::moveToTrash is available from Qt 6.3. If the platform trash backend
# is unavailable at runtime, the app reports failure and never deletes instead.
find_package(Qt6 6.3 REQUIRED COMPONENTS Widgets)

# Name ordering core. It depends on Qt Core only and is shared by the prototype
# and the focused tests, so the view and the tests exercise the same code.
add_library(files-name-sort-core STATIC
    src/core/name_comparison.cpp
    src/core/name_order_proxy_model.cpp
)
target_link_libraries(files-name-sort-core PUBLIC Qt6::Core)
target_include_directories(files-name-sort-core PUBLIC src/core)

add_executable(files-linux-prototype
    src/main.cpp
)

target_link_libraries(files-linux-prototype PRIVATE Qt6::Widgets files-name-sort-core)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(files-linux-prototype PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(files-name-sort-core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Leave QT_QPA_PLATFORM unset by default so Qt selects the active session.
# The README's test command explicitly selects Wayland to verify native use.

include(CTest)
if(BUILD_TESTING)
    # Pure standard-library test: needs no Qt at all.
    add_executable(deterministic-order-test tests/deterministic_order_test.cpp)
    add_test(NAME deterministic-order COMMAND deterministic-order-test)

    add_executable(name-comparison-test tests/name_comparison_test.cpp)
    target_link_libraries(name-comparison-test PRIVATE files-name-sort-core)
    add_test(NAME name-comparison COMMAND name-comparison-test)

    # Batch-rank proxy behavior: ordering, async updates, and index mapping.
    # It uses QCoreApplication and an in-memory model, so it runs without a
    # display and never touches real files.
    add_executable(name-order-proxy-test tests/name_order_proxy_test.cpp)
    target_link_libraries(name-order-proxy-test PRIVATE files-name-sort-core)
    target_include_directories(name-order-proxy-test PRIVATE tests)
    add_test(NAME name-order-proxy COMMAND name-order-proxy-test)
endif()
