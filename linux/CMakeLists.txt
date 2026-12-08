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

add_executable(files-linux-prototype
    src/main.cpp
)

target_link_libraries(files-linux-prototype PRIVATE Qt6::Widgets)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(files-linux-prototype PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Leave QT_QPA_PLATFORM unset by default so Qt selects the active session.
# The README's test command explicitly selects Wayland to verify native use.
