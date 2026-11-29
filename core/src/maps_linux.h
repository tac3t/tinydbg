#ifndef TINYDBG_CORE_MAPS_LINUX_H_
#define TINYDBG_CORE_MAPS_LINUX_H_

#include <sys/types.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "error.h"

namespace tinydbg::maps {

// Permission bits mirror TDBG_MAP_* in the public header; abi.cpp asserts
// that they agree.
namespace prot {
constexpr std::uint32_t kRead = 1U;
constexpr std::uint32_t kWrite = 2U;
constexpr std::uint32_t kExec = 4U;
constexpr std::uint32_t kShared = 8U;
}  // namespace prot

struct MapEntry {
  std::uint64_t start = 0;
  std::uint64_t end = 0;  // exclusive
  std::uint64_t offset = 0;
  std::uint64_t inode = 0;
  std::uint32_t prot = 0;
  std::uint32_t device_major = 0;
  std::uint32_t device_minor = 0;
  std::string path;
};

// Parses the contents of /proc/<pid>/maps.  Exposed for unit tests; malformed
// input yields kParse rather than a crash.
Status Parse(std::string_view text, std::vector<MapEntry>* out);

// Reads and parses /proc/<pid>/maps.
Result<std::vector<MapEntry>> Read(pid_t pid);

// Entries are sorted by start address after parsing.
const MapEntry* Find(const std::vector<MapEntry>& maps, std::uint64_t address);

bool RangeCovered(const std::vector<MapEntry>& maps, std::uint64_t start, std::uint64_t end);

bool ContainsExecutable(const std::vector<MapEntry>& maps, std::uint64_t address);

}  // namespace tinydbg::maps

#endif  // TINYDBG_CORE_MAPS_LINUX_H_
