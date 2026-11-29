#include "doctest.h"

#include <sys/types.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <thread>

#include "test_helpers.h"
#include "tinydbg/tinydbg.h"

TEST_CASE("abi version and status strings") {
  CHECK(tdbg_abi_version() == TDBG_ABI_VERSION);
  for (int status = TDBG_OK; status <= TDBG_ERR_SPAWN; ++status) {
    const char* text = tdbg_status_string(static_cast<tdbg_status>(status));
    REQUIRE(text != nullptr);
    CHECK(std::strlen(text) > 0);
  }
}

TEST_CASE("session create/destroy and state validation") {
  CHECK(tdbg_session_destroy(nullptr) == TDBG_OK);

  tdbg_session* session = nullptr;
  REQUIRE(tdbg_session_create(&session) == TDBG_OK);
  REQUIRE(session != nullptr);

  tdbg_u32 state = 99;
  REQUIRE(tdbg_session_state(session, &state) == TDBG_OK);
  CHECK(state == TDBG_STATE_CREATED);

  tdbg_i32 pid = -1;
  REQUIRE(tdbg_session_pid(session, &pid) == TDBG_OK);
  CHECK(pid == 0);

  tdbg_regs regs{};
  regs.struct_size = sizeof(regs);
  CHECK(tdbg_get_regs(session, &regs) == TDBG_ERR_INVALID_STATE);

  tdbg_size_t length = 0;
  REQUIRE(tdbg_last_error(session, nullptr, &length) == TDBG_OK);
  REQUIRE(length > 1);
  std::string buffer(length, '\0');
  tdbg_size_t capacity = length;
  REQUIRE(tdbg_last_error(session, buffer.data(), &capacity) == TDBG_OK);
  CHECK(capacity == length);
  CHECK(!buffer.empty());
  CHECK(buffer[0] != '\0');

  tdbg_event event{};
  event.struct_size = 0;
  CHECK(tdbg_wait(session, &event) == TDBG_ERR_INVALID_ARGUMENT);

  regs.struct_size = 0;
  CHECK(tdbg_get_regs(session, &regs) == TDBG_ERR_INVALID_ARGUMENT);

  CHECK(tdbg_session_destroy(session) == TDBG_OK);
}

TEST_CASE("session enforces thread affinity") {
  tdbg_session* session = nullptr;
  REQUIRE(tdbg_session_create(&session) == TDBG_OK);

  tdbg_status thread_status = TDBG_OK;
  std::thread worker([&]() {
    tdbg_u32 state = 0;
    thread_status = tdbg_session_state(session, &state);
  });
  worker.join();
  CHECK(thread_status == TDBG_ERR_WRONG_THREAD);

  CHECK(tdbg_session_destroy(session) == TDBG_OK);
}

TEST_CASE("spawn failure reports a spawn error") {
  tdbg_session* session = nullptr;
  REQUIRE(tdbg_session_create(&session) == TDBG_OK);
  const char* argv[] = {"/definitely/not/a/tinydbg/fixture", nullptr};
  CHECK(tdbg_spawn(session, "/definitely/not/a/tinydbg/fixture", argv) == TDBG_ERR_SPAWN);

  tdbg_u32 state = 99;
  REQUIRE(tdbg_session_state(session, &state) == TDBG_OK);
  CHECK(state == TDBG_STATE_CREATED);
  CHECK(tdbg_session_destroy(session) == TDBG_OK);
}

TEST_CASE("spawn, run, and wait through the C ABI") {
  tdbg_session* session = nullptr;
  REQUIRE(tdbg_session_create(&session) == TDBG_OK);

  const std::string program = FixturePath("hello");
  const char* argv[] = {program.c_str(), nullptr};
  REQUIRE(tdbg_spawn(session, program.c_str(), argv) == TDBG_OK);

  tdbg_u32 state = 0;
  REQUIRE(tdbg_session_state(session, &state) == TDBG_OK);
  CHECK(state == TDBG_STATE_STOPPED);

  tdbg_regs regs{};
  regs.struct_size = sizeof(regs);
  REQUIRE(tdbg_get_regs(session, &regs) == TDBG_OK);
  CHECK(regs.rip != 0);

  REQUIRE(tdbg_continue(session) == TDBG_OK);
  REQUIRE(tdbg_session_state(session, &state) == TDBG_OK);
  CHECK(state == TDBG_STATE_RUNNING);

  tdbg_event event{};
  event.struct_size = sizeof(event);
  REQUIRE(tdbg_wait(session, &event) == TDBG_OK);
  CHECK(event.kind == TDBG_EVENT_EXITED);
  CHECK(event.exit_code == 0);

  REQUIRE(tdbg_session_state(session, &state) == TDBG_OK);
  CHECK(state == TDBG_STATE_EXITED);
  CHECK(tdbg_session_destroy(session) == TDBG_OK);
}

TEST_CASE("breakpoint event crosses the C ABI") {
  tdbg_session* session = nullptr;
  REQUIRE(tdbg_session_create(&session) == TDBG_OK);

  const std::string program = FixturePath("breakpoint_target");
  const char* argv[] = {program.c_str(), nullptr};
  REQUIRE(tdbg_spawn(session, program.c_str(), argv) == TDBG_OK);

  tdbg_u64 main_address = 0;
  REQUIRE(tdbg_resolve_symbol(session, "main", &main_address) == TDBG_OK);
  CHECK(main_address != 0);

  tdbg_u32 breakpoint_id = 0;
  REQUIRE(tdbg_breakpoint_add(session, main_address, TDBG_BREAKPOINT_SOFTWARE, &breakpoint_id) ==
          TDBG_OK);
  CHECK(breakpoint_id != 0);

  REQUIRE(tdbg_continue(session) == TDBG_OK);
  tdbg_event event{};
  event.struct_size = sizeof(event);
  REQUIRE(tdbg_wait(session, &event) == TDBG_OK);
  CHECK(event.kind == TDBG_EVENT_BREAKPOINT);
  CHECK(event.address == main_address);

  tdbg_regs regs{};
  regs.struct_size = sizeof(regs);
  REQUIRE(tdbg_get_regs(session, &regs) == TDBG_OK);
  CHECK(regs.rip == main_address);

  tdbg_size_t map_count = 0;
  REQUIRE(tdbg_maps_count(session, &map_count) == TDBG_OK);
  CHECK(map_count > 0);

  tdbg_map_info map{};
  map.struct_size = sizeof(map);
  tdbg_size_t path_length = 0;
  REQUIRE(tdbg_maps_get(session, 0, &map, nullptr, &path_length) == TDBG_OK);
  CHECK(path_length >= 1);
  std::string path(path_length, '\0');
  tdbg_size_t capacity = path_length;
  REQUIRE(tdbg_maps_get(session, 0, &map, path.data(), &capacity) == TDBG_OK);
  CHECK(capacity == path_length);
  CHECK(map.end > map.start);

  REQUIRE(tdbg_breakpoint_remove_all(session) == TDBG_OK);
  CHECK(tdbg_session_destroy(session) == TDBG_OK);
}
