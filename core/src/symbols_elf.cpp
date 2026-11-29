#include "symbols_elf.h"

#include <elf.h>
#include <fcntl.h>
#include <gelf.h>
#include <libelf.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include "unique_fd.h"

namespace tinydbg {
namespace {

constexpr std::size_t kMaxSymbols = 2U * 1024U * 1024U;

struct ElfDeleter {
  void operator()(Elf* elf) const noexcept {
    if (elf != nullptr) {
      ::elf_end(elf);
    }
  }
};

using ElfPtr = std::unique_ptr<Elf, ElfDeleter>;

std::string ElfError() {
  const char* message = ::elf_errmsg(-1);
  return message == nullptr ? "unknown libelf error" : std::string(message);
}

Status ReadExecutablePath(pid_t pid, std::string* out) {
  std::string link = "/proc/" + std::to_string(pid) + "/exe";
  char buffer[4096];
  ssize_t length = ::readlink(link.c_str(), buffer, sizeof(buffer) - 1);
  if (length == -1) {
    return Status::Error(ErrorCode::kIo, "readlink(" + link + ") failed: " + ErrnoMessage(errno));
  }
  buffer[length] = '\0';
  *out = std::string(buffer, static_cast<std::size_t>(length));
  return Status::Ok();
}

bool IsResolvableSymbol(const GElf_Sym& symbol) {
  const int type = GELF_ST_TYPE(symbol.st_info);
  // Function and object symbols are useful for breakpoints and for `x`
  // against data; NOTYPE covers assembly symbols without a type.
  return type == STT_FUNC || type == STT_NOTYPE || type == STT_OBJECT || type == STT_GNU_IFUNC;
}

void CollectSymbols(Elf* elf, std::uint32_t desired_type,
                    std::unordered_map<std::string, std::uint64_t>* symbols, bool* truncated) {
  Elf_Scn* section = nullptr;
  while ((section = ::elf_nextscn(elf, section)) != nullptr) {
    GElf_Shdr header{};
    if (::gelf_getshdr(section, &header) == nullptr) {
      continue;
    }
    if (header.sh_type != desired_type || header.sh_entsize == 0 || header.sh_link == 0) {
      continue;
    }
    Elf_Data* data = ::elf_getdata(section, nullptr);
    if (data == nullptr || data->d_buf == nullptr) {
      continue;
    }
    const std::size_t count = static_cast<std::size_t>(data->d_size / header.sh_entsize);
    for (std::size_t index = 0; index < count; ++index) {
      if (symbols->size() >= kMaxSymbols) {
        *truncated = true;
        return;
      }
      if (index > static_cast<std::size_t>(INT_MAX)) {
        *truncated = true;
        return;
      }
      GElf_Sym symbol{};
      if (::gelf_getsym(data, static_cast<int>(index), &symbol) == nullptr) {
        continue;
      }
      if (!IsResolvableSymbol(symbol) || symbol.st_shndx == SHN_UNDEF ||
          symbol.st_shndx == SHN_ABS || symbol.st_value == 0) {
        continue;
      }
      const char* name = ::elf_strptr(elf, static_cast<std::size_t>(header.sh_link),
                                      static_cast<std::size_t>(symbol.st_name));
      if (name == nullptr || name[0] == '\0') {
        continue;
      }
      symbols->emplace(std::string(name), symbol.st_value);
    }
  }
}

}  // namespace

Status CheckTargetArchitecture(pid_t pid) {
  if (pid <= 0) {
    return Status::Error(ErrorCode::kInvalidArgument, "pid must be a positive integer");
  }
  std::string link = "/proc/" + std::to_string(pid) + "/exe";
  UniqueFd fd(::open(link.c_str(), O_RDONLY | O_CLOEXEC));
  if (!fd.valid()) {
    // Do not turn an attach into a failure just because /proc metadata was
    // transiently unavailable; the real operation will report its own error.
    return Status::Ok();
  }
  Elf64_Ehdr header{};
  std::size_t total = 0;
  auto* bytes = reinterpret_cast<unsigned char*>(&header);
  while (total < sizeof(header)) {
    ssize_t got = ::read(fd.get(), bytes + total, sizeof(header) - total);
    if (got > 0) {
      total += static_cast<std::size_t>(got);
      continue;
    }
    if (got == -1 && errno == EINTR) {
      continue;
    }
    break;
  }
  if (total < sizeof(header)) {
    return Status::Ok();
  }
  if (std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 || header.e_ident[EI_CLASS] != ELFCLASS64 ||
      header.e_machine != EM_X86_64) {
    return Status::Error(ErrorCode::kUnsupported,
                         "target pid " + std::to_string(pid) +
                             " is not a 64-bit x86-64 ELF executable; tinydbg v0.1 supports "
                             "x86-64 Linux targets only");
  }
  return Status::Ok();
}

Status SymbolResolver::Load(pid_t pid) {
  symbols_.clear();
  is_pie_ = false;
  truncated_ = false;
  executable_path_.clear();

  Status path_status = ReadExecutablePath(pid, &executable_path_);
  if (!path_status.ok()) {
    loaded_ = false;
    return path_status;
  }

  if (::elf_version(EV_CURRENT) == EV_NONE) {
    loaded_ = false;
    return Status::Error(ErrorCode::kIo, "libelf initialization failed: " + ElfError());
  }

  std::string link = "/proc/" + std::to_string(pid) + "/exe";
  UniqueFd fd(::open(link.c_str(), O_RDONLY | O_CLOEXEC));
  if (!fd.valid()) {
    loaded_ = false;
    return Status::Error(ErrorCode::kIo, "open(" + link + ") failed: " + ErrnoMessage(errno));
  }

  ElfPtr elf(::elf_begin(fd.get(), ELF_C_READ, nullptr));
  if (!elf) {
    loaded_ = false;
    return Status::Error(ErrorCode::kIo,
                         "elf_begin(" + executable_path_ + ") failed: " + ElfError());
  }

  GElf_Ehdr header{};
  if (::gelf_getehdr(elf.get(), &header) == nullptr) {
    loaded_ = false;
    return Status::Error(ErrorCode::kIo,
                         "gelf_getehdr(" + executable_path_ + ") failed: " + ElfError());
  }

  if (header.e_machine != EM_X86_64) {
    loaded_ = false;
    return Status::Error(ErrorCode::kUnsupported, "target executable '" + executable_path_ +
                                                      "' is not an x86-64 ELF (e_machine " +
                                                      std::to_string(header.e_machine) + ")");
  }

  if (header.e_type == ET_DYN) {
    is_pie_ = true;
    loaded_ = true;
    return Status::Ok();
  }
  if (header.e_type != ET_EXEC) {
    loaded_ = false;
    return Status::Error(ErrorCode::kUnsupported, "target executable '" + executable_path_ +
                                                      "' is not an ET_EXEC executable (ELF type " +
                                                      std::to_string(header.e_type) +
                                                      "); v0.1 supports non-PIE EXEC");
  }

  // Prefer the full symbol table; dynsym is the fallback for stripped files
  // that still export symbols.
  CollectSymbols(elf.get(), SHT_SYMTAB, &symbols_, &truncated_);
  CollectSymbols(elf.get(), SHT_DYNSYM, &symbols_, &truncated_);
  loaded_ = true;
  return Status::Ok();
}

Status SymbolResolver::Resolve(pid_t pid, std::string_view name, std::uint64_t* out_address) {
  if (out_address == nullptr || name.empty()) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "a non-empty symbol name and out address are required");
  }
  if (!loaded_) {
    Status load_status = Load(pid);
    if (!load_status.ok()) {
      return load_status;
    }
  }
  if (is_pie_) {
    return Status::Error(ErrorCode::kUnsupported,
                         "symbol resolution for PIE targets ('" + executable_path_ +
                             "') requires load-bias support (milestone v0.3). Use a non-PIE "
                             "executable or a runtime address.");
  }
  auto it = symbols_.find(std::string(name));
  if (it == symbols_.end()) {
    std::string message =
        "symbol '" + std::string(name) + "' was not found in '" + executable_path_ + "'";
    if (truncated_) {
      message +=
          " (the symbol table search was truncated at " + std::to_string(kMaxSymbols) + " entries)";
    }
    return Status::Error(ErrorCode::kNotFound, std::move(message));
  }
  *out_address = it->second;
  return Status::Ok();
}

void SymbolResolver::Invalidate() {
  loaded_ = false;
  is_pie_ = false;
  truncated_ = false;
  executable_path_.clear();
  symbols_.clear();
}

}  // namespace tinydbg
