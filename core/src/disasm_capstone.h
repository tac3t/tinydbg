#ifndef TINYDBG_CORE_DISASM_CAPSTONE_H_
#define TINYDBG_CORE_DISASM_CAPSTONE_H_

#include <sys/types.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "error.h"

namespace tinydbg {

constexpr std::size_t kMaxDisassembleInstructions = 256;
constexpr std::size_t kMaxInstructionBytes = 16;

struct Instruction {
  std::uint64_t address = 0;
  std::uint32_t size = 0;
  std::array<std::uint8_t, kMaxInstructionBytes> bytes{};
  std::string mnemonic;
  std::string operands;
};

// Disassembles target memory (not the on-disk file), Intel syntax.  Stops at
// invalid bytes; *out may be empty.  The tracee must be stopped.
Status Disassemble(pid_t pid, std::uint64_t address, std::size_t max_instructions,
                   std::vector<Instruction>* out);

}  // namespace tinydbg

#endif  // TINYDBG_CORE_DISASM_CAPSTONE_H_
