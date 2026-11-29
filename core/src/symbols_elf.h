#ifndef TINYDBG_CORE_SYMBOLS_ELF_H_
#define TINYDBG_CORE_SYMBOLS_ELF_H_

#include <sys/types.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include "error.h"

namespace tinydbg {

// Best-effort /proc/<pid>/exe architecture check used by spawn/attach.  An
// unreadable executable is not fatal here (later symbol/memory operations may
// still work); a readable non-x86-64 ELF is rejected with kUnsupported.
Status CheckTargetArchitecture(pid_t pid);

// Resolves symbol names in the target's main executable.
//
// v0.1 scope: ELF symbol tables (SHT_SYMTAB, then SHT_DYNSYM) of a non-PIE
// ET_EXEC.  Shared-library symbols, DWARF line info, split debug files, and
// PIE load bias are later milestones.  The cache is invalidated on exec.
class SymbolResolver {
 public:
  Status Resolve(pid_t pid, std::string_view name, std::uint64_t* out_address);

  void Invalidate();

 private:
  Status Load(pid_t pid);

  bool loaded_ = false;
  bool is_pie_ = false;
  bool truncated_ = false;
  std::string executable_path_;
  std::unordered_map<std::string, std::uint64_t> symbols_;
};

}  // namespace tinydbg

#endif  // TINYDBG_CORE_SYMBOLS_ELF_H_
