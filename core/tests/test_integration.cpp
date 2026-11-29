#include "doctest.h"

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "session.h"
#include "test_helpers.h"

using tinydbg::ErrorCode;
using tinydbg::Event;
using tinydbg::EventKind;
using tinydbg::Registers;
using tinydbg::Session;
using tinydbg::State;

namespace {

std::unique_ptr<Session> NewSession() {
  auto result = Session::Create();
  REQUIRE(result.ok());
  return std::move(result).value();
}

void SpawnFixture(Session& session, const char* name) {
  const std::string path = FixturePath(name);
  const tinydbg::Status status = session.Spawn(path, {path});
  REQUIRE(status.ok());
}

std::uint64_t ResolveSymbol(Session& session, const char* name) {
  std::uint64_t address = 0;
  const tinydbg::Status status = session.ResolveSymbol(name, &address);
  REQUIRE(status.ok());
  return address;
}

}  // namespace

TEST_CASE("invalid operations are rejected by state") {
  auto session = NewSession();
  Event event;
  CHECK(session->Wait(&event).code == ErrorCode::kInvalidState);
  CHECK(session->Continue().code == ErrorCode::kInvalidState);
  CHECK(session->Step().code == ErrorCode::kInvalidState);
  Registers regs;
  CHECK(session->GetRegisters(&regs).code == ErrorCode::kInvalidState);
  session->Destroy();
}

TEST_CASE("breakpoint, step over, memory, maps, disassembly, exit") {
  auto session = NewSession();
  SpawnFixture(*session, "breakpoint_target");
  const pid_t pid = session->pid();

  const std::uint64_t main_address = ResolveSymbol(*session, "main");
  CHECK(main_address != 0);

  std::uint32_t id = 0;
  REQUIRE(session->AddBreakpoint(main_address, 1, &id).ok());
  CHECK(id != 0);

  REQUIRE(session->Continue().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kBreakpoint);
  CHECK(event.address == main_address);
  CHECK(event.signal == SIGTRAP);

  Registers registers;
  REQUIRE(session->GetRegisters(&registers).ok());
  CHECK(registers.rip == main_address);

  std::uint8_t original = 0;
  std::size_t read = 0;
  REQUIRE(session->ReadMemory(main_address, &original, 1, &read).ok());
  CHECK(read == 1);
  CHECK(original != 0xCC);

  const std::uint64_t buffer_address = ResolveSymbol(*session, "g_buffer");
  std::array<std::uint8_t, 4> initial{};
  REQUIRE(session->ReadMemory(buffer_address, initial.data(), initial.size(), &read).ok());
  CHECK(read == initial.size());
  CHECK(initial[0] == 0x10);
  CHECK(initial[3] == 0x13);

  const std::array<std::uint8_t, 2> patch{0xAA, 0xBB};
  std::size_t written = 0;
  REQUIRE(session->WriteMemory(buffer_address, patch.data(), patch.size(), &written).ok());
  CHECK(written == patch.size());
  std::array<std::uint8_t, 2> patched{};
  REQUIRE(session->ReadMemory(buffer_address, patched.data(), patched.size(), &read).ok());
  CHECK(read == patched.size());
  CHECK(patched == patch);

  std::size_t map_count = 0;
  REQUIRE(session->MapsCount(&map_count).ok());
  CHECK(map_count > 0);
  bool found_main_mapping = false;
  for (std::size_t index = 0; index < map_count; ++index) {
    tinydbg::maps::MapEntry map;
    REQUIRE(session->GetMap(index, &map).ok());
    if (main_address >= map.start && main_address < map.end) {
      found_main_mapping = true;
      CHECK((map.prot & tinydbg::maps::prot::kExec) != 0);
      break;
    }
  }
  CHECK(found_main_mapping);

  std::vector<tinydbg::Instruction> instructions;
  REQUIRE(session->Disassemble(main_address, 4, &instructions).ok());
  REQUIRE(!instructions.empty());
  CHECK(instructions[0].address == main_address);
  CHECK(instructions[0].size > 0);
  CHECK(!instructions[0].mnemonic.empty());
  const std::uint32_t first_instruction_size = instructions[0].size;

  REQUIRE(session->Step().ok());
  Event step_event;
  REQUIRE(session->Wait(&step_event).ok());
  CHECK(step_event.kind == EventKind::kStep);
  REQUIRE(session->GetRegisters(&registers).ok());
  CHECK(registers.rip == main_address + first_instruction_size);

  REQUIRE(session->Continue().ok());
  Event exit_event;
  REQUIRE(session->Wait(&exit_event).ok());
  CHECK(exit_event.kind == EventKind::kExited);
  CHECK(exit_event.exit_code == 0);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("continue to exit and reap") {
  auto session = NewSession();
  SpawnFixture(*session, "hello");
  const pid_t pid = session->pid();

  REQUIRE(session->Continue().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kExited);
  CHECK(event.exit_code == 0);
  CHECK(session->state() == State::kExited);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("single step without a breakpoint") {
  auto session = NewSession();
  SpawnFixture(*session, "hello");
  const pid_t pid = session->pid();

  Registers before;
  REQUIRE(session->GetRegisters(&before).ok());
  REQUIRE(session->Step().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kStep);
  Registers after;
  REQUIRE(session->GetRegisters(&after).ok());
  CHECK(after.rip != before.rip);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("signal delivery stop and re-delivery") {
  auto session = NewSession();
  SpawnFixture(*session, "signal_target");
  const pid_t pid = session->pid();

  REQUIRE(session->Continue().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kSignal);
  CHECK(event.signal == SIGUSR1);

  REQUIRE(session->Continue().ok());
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kExited);
  CHECK(event.exit_code == 0);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("signaled exit is reported") {
  auto session = NewSession();
  SpawnFixture(*session, "crash_target");
  const pid_t pid = session->pid();

  REQUIRE(session->Continue().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kSignal);
  CHECK(event.signal == SIGSEGV);

  REQUIRE(session->Continue().ok());
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kSignaled);
  CHECK(event.signal == SIGSEGV);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("PIE symbol resolution is explicitly unsupported in v0.1") {
  auto session = NewSession();
  SpawnFixture(*session, "pie_target");
  const pid_t pid = session->pid();

  std::uint64_t address = 0;
  const tinydbg::Status status = session->ResolveSymbol("main", &address);
  CHECK(!status.ok());
  CHECK(status.code == ErrorCode::kUnsupported);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("duplicate breakpoint and cleanup after an error") {
  auto session = NewSession();
  SpawnFixture(*session, "breakpoint_target");
  const pid_t pid = session->pid();
  const std::uint64_t main_address = ResolveSymbol(*session, "main");

  std::uint32_t id = 0;
  REQUIRE(session->AddBreakpoint(main_address, 1, &id).ok());
  const tinydbg::Status duplicate = session->AddBreakpoint(main_address, 1, &id);
  CHECK(!duplicate.ok());
  CHECK(duplicate.code == ErrorCode::kInvalidArgument);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("removing a breakpoint before continuing leaves no trap") {
  auto session = NewSession();
  SpawnFixture(*session, "breakpoint_target");
  const pid_t pid = session->pid();
  const std::uint64_t main_address = ResolveSymbol(*session, "main");

  std::uint32_t id = 0;
  REQUIRE(session->AddBreakpoint(main_address, 1, &id).ok());
  REQUIRE(session->RemoveBreakpoint(main_address).ok());
  CHECK(session->RemoveBreakpoint(main_address).code == ErrorCode::kNotFound);

  REQUIRE(session->Continue().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kExited);
  CHECK(event.exit_code == 0);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("destroy while stopped kills and reaps a spawned target") {
  auto session = NewSession();
  SpawnFixture(*session, "breakpoint_target");
  const pid_t pid = session->pid();
  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("attach, detach, and attached-target cleanup") {
  char template_path[] = "/tmp/tinydbg-attach-XXXXXX";
  const int fd = ::mkstemp(template_path);
  REQUIRE(fd >= 0);
  ::close(fd);
  ::unlink(template_path);
  const std::string pidfile(template_path);

  const std::string fixture = FixturePath("longrun_target");
  const pid_t child = ::fork();
  REQUIRE(child >= 0);
  if (child == 0) {
    ::setenv("TINYDBG_TEST_PIDFILE", pidfile.c_str(), 1);
    ::execl(fixture.c_str(), fixture.c_str(), static_cast<char*>(nullptr));
    ::_exit(127);
  }
  ChildGuard child_guard(child);
  REQUIRE(WaitForFile(pidfile));

  auto session = NewSession();
  const tinydbg::Status attach_status = session->Attach(child);
  if (!attach_status.ok() && attach_status.code == ErrorCode::kPermission) {
    MESSAGE("skipping attach test: " << attach_status.message);
    ::unlink(pidfile.c_str());
    return;
  }
  REQUIRE(attach_status.ok());
  CHECK(session->state() == State::kStopped);

  Registers registers;
  REQUIRE(session->GetRegisters(&registers).ok());
  CHECK(registers.rip != 0);

  REQUIRE(session->Detach().ok());
  CHECK(session->state() == State::kDetached);
  CHECK(ProcessAlive(child));

  auto second = NewSession();
  REQUIRE(second->Attach(child).ok());
  second->Destroy();
  CHECK(ProcessAlive(child));

  ::unlink(pidfile.c_str());
}

TEST_CASE("software breakpoint on an existing int3 is rejected") {
  auto session = NewSession();
  SpawnFixture(*session, "breakpoint_target");
  const pid_t pid = session->pid();
  const std::uint64_t main_address = ResolveSymbol(*session, "main");

  std::uint32_t id = 0;
  REQUIRE(session->AddBreakpoint(main_address, 1, &id).ok());
  REQUIRE(session->Continue().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kBreakpoint);
  REQUIRE(session->RemoveBreakpoint(main_address).ok());

  const std::uint8_t int3 = 0xCC;
  std::size_t written = 0;
  REQUIRE(session->WriteMemory(main_address, &int3, 1, &written).ok());
  CHECK(written == 1);

  const tinydbg::Status status = session->AddBreakpoint(main_address, 1, &id);
  CHECK(!status.ok());
  CHECK(status.code == ErrorCode::kInvalidArgument);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("runtime exec is reported and clears breakpoints") {
  auto session = NewSession();
  SpawnFixture(*session, "exec_target");
  const pid_t pid = session->pid();

  const std::uint64_t never_address = ResolveSymbol(*session, "exec_never_called");
  std::uint32_t id = 0;
  REQUIRE(session->AddBreakpoint(never_address, 1, &id).ok());

  REQUIRE(session->Continue().ok());
  Event event;
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kExec);
  CHECK(event.ptrace_event != 0);

  CHECK(session->RemoveBreakpoint(never_address).code == ErrorCode::kNotFound);

  REQUIRE(session->Continue().ok());
  REQUIRE(session->Wait(&event).ok());
  CHECK(event.kind == EventKind::kExited);
  CHECK(event.exit_code == 0);

  session->Destroy();
  CHECK(WaitForProcessGone(pid));
}

TEST_CASE("target architecture probe accepts an x86-64 process") {
  CHECK(tinydbg::CheckTargetArchitecture(::getpid()).ok());
}
