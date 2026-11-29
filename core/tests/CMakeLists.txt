find_package(Threads REQUIRED)

set(TINYDBG_FIXTURE_DIR "${CMAKE_BINARY_DIR}/fixtures")

function(tinydbg_add_fixture name)
  add_executable(${name} ${PROJECT_SOURCE_DIR}/tests/fixtures/${name}.c)
  target_compile_options(${name} PRIVATE
    -g -O0 -fno-omit-frame-pointer -fno-pie
    -D_GNU_SOURCE -Wall -Wextra)
  target_link_options(${name} PRIVATE -no-pie)
  set_target_properties(${name} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${TINYDBG_FIXTURE_DIR}")
endfunction()

tinydbg_add_fixture(hello)
tinydbg_add_fixture(breakpoint_target)
tinydbg_add_fixture(signal_target)
tinydbg_add_fixture(crash_target)
tinydbg_add_fixture(exec_target)
tinydbg_add_fixture(longrun_target)

add_executable(pie_target ${PROJECT_SOURCE_DIR}/tests/fixtures/pie_target.c)
target_compile_options(pie_target PRIVATE
  -g -O0 -fno-omit-frame-pointer -fPIE
  -D_GNU_SOURCE -Wall -Wextra)
target_link_options(pie_target PRIVATE -pie)
set_target_properties(pie_target PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${TINYDBG_FIXTURE_DIR}")

add_library(tinydbg_doctest INTERFACE)
target_include_directories(tinydbg_doctest SYSTEM INTERFACE
  ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/doctest)

add_executable(tinydbg_tests
  main.cpp
  test_abi.cpp
  test_address.cpp
  test_integration.cpp
  test_maps.cpp
)

target_include_directories(tinydbg_tests PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/../src
)
target_link_libraries(tinydbg_tests PRIVATE
  tinydbg_internal
  tinydbg_doctest
  Threads::Threads
)
target_compile_definitions(tinydbg_tests PRIVATE
  TINYDBG_FIXTURES_DIR="${TINYDBG_FIXTURE_DIR}")
target_compile_options(tinydbg_tests PRIVATE
  -Wall -Wextra -Wpedantic -Werror -Wshadow -Wformat=2 -Wundef)

if(TINYDBG_ENABLE_SANITIZERS)
  target_compile_options(tinydbg_tests PRIVATE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(tinydbg_tests PRIVATE -fsanitize=address,undefined)
endif()

add_dependencies(tinydbg_tests
  hello breakpoint_target signal_target crash_target exec_target longrun_target pie_target)

add_test(NAME tinydbg_tests COMMAND tinydbg_tests)
set_tests_properties(tinydbg_tests PROPERTIES TIMEOUT 120)
