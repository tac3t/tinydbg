#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "memory.h"

#include <sys/uio.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "address.h"
#include "tracer_linux.h"

namespace tinydbg::memory {
namespace {

constexpr std::uint64_t kWordSize = sizeof(long);

std::uint64_t AlignDown(std::uint64_t address) { return address & ~(kWordSize - 1U); }

// Reads as many bytes as possible with PTRACE_PEEKDATA, stopping at the first
// unmapped page.  Returns OK even for a partial transfer.
Status ReadPtrace(pid_t pid, std::uint64_t address, std::uint8_t* destination, std::size_t size,
                  std::size_t* out_read) {
  std::size_t done = 0;
  Status last_error =
      Status::Error(ErrorCode::kMemory, "no bytes readable at " + HexAddress(address));
  while (done < size) {
    std::uint64_t current = address + done;
    std::uint64_t aligned = AlignDown(current);
    std::size_t offset = static_cast<std::size_t>(current - aligned);
    std::uint64_t word = 0;
    Status status = tracer::PeekWord(pid, aligned, &word);
    if (!status.ok()) {
      last_error = std::move(status);
      break;
    }
    std::size_t chunk = std::min<std::size_t>(kWordSize - offset, size - done);
    std::memcpy(destination + done, reinterpret_cast<const std::uint8_t*>(&word) + offset, chunk);
    done += chunk;
  }
  *out_read = done;
  if (done == 0) {
    last_error.code = ErrorCode::kMemory;
    last_error.message =
        "ptrace memory read at " + HexAddress(address) + " failed: " + last_error.message;
    return last_error;
  }
  return Status::Ok();
}

Status WritePtrace(pid_t pid, std::uint64_t address, const std::uint8_t* source, std::size_t size,
                   std::size_t* out_written) {
  std::size_t done = 0;
  Status last_error =
      Status::Error(ErrorCode::kMemory, "no bytes writable at " + HexAddress(address));
  while (done < size) {
    std::uint64_t current = address + done;
    std::uint64_t aligned = AlignDown(current);
    std::size_t offset = static_cast<std::size_t>(current - aligned);
    std::size_t chunk = std::min<std::size_t>(kWordSize - offset, size - done);
    std::uint64_t word = 0;
    if (offset != 0 || chunk != kWordSize) {
      Status peek_status = tracer::PeekWord(pid, aligned, &word);
      if (!peek_status.ok()) {
        last_error = std::move(peek_status);
        break;
      }
    }
    std::memcpy(reinterpret_cast<std::uint8_t*>(&word) + offset, source + done, chunk);
    Status poke_status = tracer::PokeWord(pid, aligned, word);
    if (!poke_status.ok()) {
      last_error = std::move(poke_status);
      break;
    }
    done += chunk;
  }
  *out_written = done;
  if (done != size) {
    last_error.code = ErrorCode::kMemory;
    last_error.message = "ptrace memory write at " + HexAddress(address) + " stopped after " +
                         std::to_string(done) + " of " + std::to_string(size) +
                         " bytes: " + last_error.message;
    return last_error;
  }
  return Status::Ok();
}

}  // namespace

Status Read(pid_t pid, std::uint64_t address, void* buffer, std::size_t size,
            std::size_t* out_read) {
  if (out_read == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out_read must not be NULL");
  }
  *out_read = 0;
  if (size > kMaxTransferBytes) {
    return Status::Error(ErrorCode::kInvalidArgument, "read size exceeds the transfer limit");
  }
  if (!ValidUserRange(address, size)) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "invalid or overflowing target address range");
  }
  if (size == 0) {
    return Status::Ok();
  }
  if (buffer == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "buffer must not be NULL for a non-empty read");
  }

  std::size_t done = 0;
  int process_vm_errno = 0;
  while (done < size) {
    iovec local{buffer == nullptr ? nullptr : static_cast<std::uint8_t*>(buffer) + done,
                size - done};
    iovec remote{reinterpret_cast<void*>(static_cast<std::uintptr_t>(address + done)), size - done};
    ssize_t result = ::process_vm_readv(pid, &local, 1, &remote, 1, 0);
    if (result > 0) {
      done += static_cast<std::size_t>(result);
      if (static_cast<std::size_t>(result) < local.iov_len) {
        // A page fault stopped the bulk transfer; try ptrace for the rest.
        break;
      }
      continue;
    }
    if (result == -1 && errno == EINTR) {
      continue;
    }
    process_vm_errno = result == -1 ? errno : 0;
    break;
  }

  if (done < size) {
    std::size_t fallback_read = 0;
    Status fallback_status =
        ReadPtrace(pid, address + done, static_cast<std::uint8_t*>(buffer) + done, size - done,
                   &fallback_read);
    done += fallback_read;
    *out_read = done;
    if (done == 0) {
      if (!fallback_status.ok()) {
        return fallback_status;
      }
      return Status::Error(
          ErrorCode::kMemory,
          "process_vm_readv read 0 bytes" +
              (process_vm_errno != 0 ? ": " + ErrnoMessage(process_vm_errno) : std::string()));
    }
    return Status::Ok();
  }

  *out_read = done;
  return Status::Ok();
}

Status Write(pid_t pid, std::uint64_t address, const void* buffer, std::size_t size,
             std::size_t* out_written) {
  if (out_written == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out_written must not be NULL");
  }
  *out_written = 0;
  if (size > kMaxTransferBytes) {
    return Status::Error(ErrorCode::kInvalidArgument, "write size exceeds the transfer limit");
  }
  if (!ValidUserRange(address, size)) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "invalid or overflowing target address range");
  }
  if (size == 0) {
    return Status::Ok();
  }
  if (buffer == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         "buffer must not be NULL for a non-empty write");
  }

  std::size_t done = 0;
  int process_vm_errno = 0;
  while (done < size) {
    iovec local{const_cast<void*>(
                    static_cast<const void*>(static_cast<const std::uint8_t*>(buffer) + done)),
                size - done};
    iovec remote{reinterpret_cast<void*>(static_cast<std::uintptr_t>(address + done)), size - done};
    ssize_t result = ::process_vm_writev(pid, &local, 1, &remote, 1, 0);
    if (result > 0) {
      done += static_cast<std::size_t>(result);
      if (static_cast<std::size_t>(result) < local.iov_len) {
        break;
      }
      continue;
    }
    if (result == -1 && errno == EINTR) {
      continue;
    }
    process_vm_errno = result == -1 ? errno : 0;
    break;
  }

  if (done < size) {
    std::size_t fallback_written = 0;
    Status fallback_status =
        WritePtrace(pid, address + done, static_cast<const std::uint8_t*>(buffer) + done,
                    size - done, &fallback_written);
    done += fallback_written;
    *out_written = done;
    if (done != size) {
      if (!fallback_status.ok()) {
        return fallback_status;
      }
      return Status::Error(
          ErrorCode::kMemory,
          "process_vm_writev wrote " + std::to_string(done) + " of " + std::to_string(size) +
              " bytes" +
              (process_vm_errno != 0 ? ": " + ErrnoMessage(process_vm_errno) : std::string()));
    }
    return Status::Ok();
  }

  *out_written = done;
  return Status::Ok();
}

Status PeekByte(pid_t pid, std::uint64_t address, std::uint8_t* out) {
  if (out == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out must not be NULL");
  }
  std::uint64_t aligned = AlignDown(address);
  std::size_t offset = static_cast<std::size_t>(address - aligned);
  std::uint64_t word = 0;
  Status status = tracer::PeekWord(pid, aligned, &word);
  if (!status.ok()) {
    return status;
  }
  std::memcpy(out, reinterpret_cast<const std::uint8_t*>(&word) + offset, sizeof(*out));
  return Status::Ok();
}

Status PokeByte(pid_t pid, std::uint64_t address, std::uint8_t value) {
  std::uint64_t aligned = AlignDown(address);
  std::size_t offset = static_cast<std::size_t>(address - aligned);
  std::uint64_t word = 0;
  Status status = tracer::PeekWord(pid, aligned, &word);
  if (!status.ok()) {
    return status;
  }
  std::memcpy(reinterpret_cast<std::uint8_t*>(&word) + offset, &value, sizeof(value));
  return tracer::PokeWord(pid, aligned, word);
}

}  // namespace tinydbg::memory
