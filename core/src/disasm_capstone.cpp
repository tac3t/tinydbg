#include "disasm_capstone.h"

#include <capstone/capstone.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "memory.h"

namespace tinydbg {
namespace {

constexpr std::size_t kMaxX86InstructionLength = 15;

class CapstoneHandle {
 public:
  CapstoneHandle() = default;
  ~CapstoneHandle() {
    if (handle_ != 0) {
      ::cs_close(&handle_);
    }
  }

  CapstoneHandle(const CapstoneHandle&) = delete;
  CapstoneHandle& operator=(const CapstoneHandle&) = delete;

  cs_err Open() {
    cs_err error = ::cs_open(CS_ARCH_X86, CS_MODE_64, &handle_);
    if (error == CS_ERR_OK) {
      error = ::cs_option(handle_, CS_OPT_SYNTAX, CS_OPT_SYNTAX_INTEL);
    }
    return error;
  }

  csh get() const { return handle_; }

 private:
  csh handle_ = 0;
};

}  // namespace

Status Disassemble(pid_t pid, std::uint64_t address, std::size_t max_instructions,
                   std::vector<Instruction>* out) {
  if (out == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out must not be NULL");
  }
  out->clear();
  if (max_instructions == 0 || max_instructions > kMaxDisassembleInstructions) {
    return Status::Error(
        ErrorCode::kInvalidArgument,
        "instruction count must be 1.." + std::to_string(kMaxDisassembleInstructions));
  }

  const std::size_t bytes_to_read = max_instructions * kMaxX86InstructionLength;
  std::vector<std::uint8_t> code(bytes_to_read);
  std::size_t bytes_read = 0;
  Status read_status = memory::Read(pid, address, code.data(), code.size(), &bytes_read);
  if (!read_status.ok() || bytes_read == 0) {
    if (!read_status.ok()) {
      return read_status;
    }
    return Status::Error(ErrorCode::kMemory,
                         "no instructions could be read at " + HexAddress(address));
  }
  code.resize(bytes_read);

  CapstoneHandle handle;
  cs_err open_error = handle.Open();
  if (open_error != CS_ERR_OK) {
    return Status::Error(ErrorCode::kInternal, std::string("capstone initialization failed: ") +
                                                   ::cs_strerror(open_error));
  }

  cs_insn* raw_instructions = nullptr;
  const std::size_t decoded = ::cs_disasm(handle.get(), code.data(), code.size(), address,
                                          max_instructions, &raw_instructions);
  if (decoded == 0) {
    cs_err disasm_error = ::cs_errno(handle.get());
    if (disasm_error != CS_ERR_OK) {
      return Status::Error(ErrorCode::kInternal, std::string("capstone disassembly failed: ") +
                                                     ::cs_strerror(disasm_error));
    }
    return Status::Ok();
  }

  struct InstructionDeleter {
    std::size_t count = 0;
    void operator()(cs_insn* instructions) const noexcept {
      if (instructions != nullptr) {
        ::cs_free(instructions, count);
      }
    }
  };
  std::unique_ptr<cs_insn, InstructionDeleter> instructions(raw_instructions,
                                                            InstructionDeleter{decoded});

  out->reserve(decoded);
  for (std::size_t index = 0; index < decoded; ++index) {
    const cs_insn& raw = instructions.get()[index];
    Instruction instruction;
    instruction.address = raw.address;
    instruction.size = raw.size;
    std::copy_n(raw.bytes, std::min<std::size_t>(raw.size, instruction.bytes.size()),
                instruction.bytes.begin());
    instruction.mnemonic = raw.mnemonic;
    instruction.operands = raw.op_str;
    out->push_back(std::move(instruction));
  }
  return Status::Ok();
}

}  // namespace tinydbg
