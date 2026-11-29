#ifndef TINYDBG_CORE_ERROR_H_
#define TINYDBG_CORE_ERROR_H_

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace tinydbg {

// Error codes mirror tdbg_status in the public header.  abi.cpp static_asserts
// that the values agree.
enum class ErrorCode : std::uint32_t {
  kOk = 0,
  kInvalidArgument = 1,
  kInvalidState = 2,
  kNotFound = 3,
  kSyscall = 4,
  kPtrace = 5,
  kUnsupported = 6,
  kIo = 7,
  kParse = 8,
  kUnknownStop = 9,
  kInternal = 10,
  kMemory = 11,
  kBufferTooSmall = 12,
  kPermission = 13,
  kWrongThread = 14,
  kSpawn = 15,
};

struct Status {
  ErrorCode code = ErrorCode::kOk;
  std::string message;

  [[nodiscard]] bool ok() const noexcept { return code == ErrorCode::kOk; }

  static Status Ok() { return {}; }
  static Status Error(ErrorCode code, std::string message) {
    return Status{code, std::move(message)};
  }
};

// A value or a Status.  Prefer returning Status through an out-parameter for
// non-trivial values in hot paths; this helper keeps normal control flow
// exception-free.
template <typename T>
class Result {
 public:
  Result(T value) : storage_(std::in_place_index<0>, std::move(value)) {}

  static Result Ok(T value) { return Result(std::move(value)); }
  static Result Err(Status status) { return Result(std::in_place_index<1>, std::move(status)); }

  [[nodiscard]] bool ok() const noexcept { return storage_.index() == 0; }
  explicit operator bool() const noexcept { return ok(); }

  T& value() & { return std::get<0>(storage_); }
  const T& value() const& { return std::get<0>(storage_); }
  T&& value() && { return std::get<0>(std::move(storage_)); }

  Status& status() & { return std::get<1>(storage_); }
  const Status& status() const& { return std::get<1>(storage_); }

 private:
  explicit Result(std::in_place_index_t<1> tag, Status status) : storage_(tag, std::move(status)) {}

  std::variant<T, Status> storage_;
};

std::string ErrnoMessage(int error_number);
std::string HexAddress(std::uint64_t address);

}  // namespace tinydbg

#endif  // TINYDBG_CORE_ERROR_H_
