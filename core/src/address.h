#ifndef TINYDBG_CORE_ADDRESS_H_
#define TINYDBG_CORE_ADDRESS_H_

#include <cstddef>
#include <cstdint>
#include <limits>

namespace tinydbg {

// Lower-half canonical user addresses.  Linux x86-64 user space may use
// 48-bit or 57-bit virtual addresses; anything below 2^56 with bit 56 clear
// is canonical in both modes.  Non-canonical addresses are rejected before
// they reach ptrace()/process_vm_*().
constexpr std::uint64_t kMaxCanonicalUserAddress = 0x00FFFFFFFFFFFFFFULL;

inline bool IsCanonicalUserAddress(std::uint64_t address) {
  return address <= kMaxCanonicalUserAddress;
}

// Returns true when address + size does not overflow.  size may be zero.
inline bool CheckedAdd(std::uint64_t address, std::uint64_t size, std::uint64_t* out) {
  if (size > std::numeric_limits<std::uint64_t>::max() - address) {
    return false;
  }
  *out = address + size;
  return true;
}

// Validates a half-open range [address, address+size) for target memory
// access.  A zero-sized range is valid at a canonical address.
inline bool ValidUserRange(std::uint64_t address, std::size_t size) {
  if (!IsCanonicalUserAddress(address)) {
    return false;
  }
  std::uint64_t end = 0;
  if (!CheckedAdd(address, static_cast<std::uint64_t>(size), &end)) {
    return false;
  }
  if (size == 0) {
    return true;
  }
  // end is exclusive; the last addressed byte must also be canonical.
  return IsCanonicalUserAddress(end - 1);
}

}  // namespace tinydbg

#endif  // TINYDBG_CORE_ADDRESS_H_
