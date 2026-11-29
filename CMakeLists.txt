cmake_minimum_required(VERSION 3.25)

project(tinydbg VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR
    "libtinydbg supports Linux x86-64 only in v0.x. "
    "Build inside a Linux VM or container; macOS/Windows ptrace semantics differ.")
endif()

if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|AMD64)$")
  message(FATAL_ERROR "libtinydbg supports x86-64 only in v0.x. Found: ${CMAKE_SYSTEM_PROCESSOR}")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)
include(CTest)

option(TINYDBG_ENABLE_SANITIZERS
       "Build the core library and C++ tests with AddressSanitizer/UBSan" OFF)

add_subdirectory(core)
