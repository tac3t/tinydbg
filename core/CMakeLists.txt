find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
pkg_check_modules(LIBELF REQUIRED IMPORTED_TARGET libelf)
pkg_check_modules(CAPSTONE REQUIRED IMPORTED_TARGET capstone)

set(TINYDBG_CORE_SOURCES
  src/abi.cpp
  src/breakpoints_software.cpp
  src/disasm_capstone.cpp
  src/error.cpp
  src/maps_linux.cpp
  src/memory.cpp
  src/registers_x86_64.cpp
  src/session.cpp
  src/symbols_elf.cpp
  src/tracer_linux.cpp
)

add_library(tinydbg SHARED ${TINYDBG_CORE_SOURCES})
add_library(tinydbg::tinydbg ALIAS tinydbg)

target_include_directories(tinydbg
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(tinydbg
  PRIVATE
    PkgConfig::LIBELF
    PkgConfig::CAPSTONE
    Threads::Threads
)

target_compile_definitions(tinydbg PRIVATE _GNU_SOURCE)
target_compile_options(tinydbg PRIVATE
  -Wall -Wextra -Wpedantic -Werror
  -Wshadow -Wformat=2 -Wundef
)

if(TINYDBG_ENABLE_SANITIZERS)
  target_compile_options(tinydbg PRIVATE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(tinydbg PRIVATE -fsanitize=address,undefined)
endif()

set_target_properties(tinydbg PROPERTIES
  VERSION ${PROJECT_VERSION}
  SOVERSION 1
  POSITION_INDEPENDENT_CODE ON
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON
)

install(TARGETS tinydbg
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  PATTERN ".DS_Store" EXCLUDE
  PATTERN "*~" EXCLUDE)

configure_file(tinydbg.pc.in
               ${CMAKE_CURRENT_BINARY_DIR}/tinydbg.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/tinydbg.pc
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

if(BUILD_TESTING)
  # C++ tests use internal C++ APIs, while the installed shared library hides
  # everything except tdbg_* (CXX_VISIBILITY_PRESET hidden).  Build a separate
  # internal static core with normal visibility for the tests; it is never
  # installed and does not change the shipped ABI surface.
  add_library(tinydbg_internal STATIC ${TINYDBG_CORE_SOURCES})
  target_include_directories(tinydbg_internal
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE
      ${CMAKE_CURRENT_SOURCE_DIR}/src
  )
  target_link_libraries(tinydbg_internal
    PUBLIC
      PkgConfig::LIBELF
      PkgConfig::CAPSTONE
      Threads::Threads
  )
  target_compile_definitions(tinydbg_internal PRIVATE _GNU_SOURCE)
  target_compile_options(tinydbg_internal PRIVATE
    -Wall -Wextra -Wpedantic -Werror
    -Wshadow -Wformat=2 -Wundef
  )
  set_target_properties(tinydbg_internal PROPERTIES
    POSITION_INDEPENDENT_CODE ON
  )
  if(TINYDBG_ENABLE_SANITIZERS)
    target_compile_options(tinydbg_internal PRIVATE
      -fsanitize=address,undefined -fno-omit-frame-pointer)
  endif()

  add_subdirectory(tests)
endif()
