#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "maps_linux.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <limits>
#include <system_error>
#include <utility>

#include "unique_fd.h"

namespace tinydbg::maps {
namespace {

constexpr std::size_t kMaxMapsBytes = 16U * 1024U * 1024U;

std::string_view SkipSpaces(std::string_view text, std::size_t* position) {
  while (*position < text.size() && text[*position] == ' ') {
    ++*position;
  }
  return text.substr(*position);
}

bool ParseUnsigned(std::string_view text, int base, std::uint64_t* out, std::size_t* consumed) {
  if (text.empty()) {
    return false;
  }
  std::uint64_t value = 0;
  const char* first = text.data();
  const char* last = text.data() + text.size();
  auto result = std::from_chars(first, last, value, base);
  if (result.ec != std::errc{} || result.ptr == first) {
    return false;
  }
  *out = value;
  *consumed = static_cast<std::size_t>(result.ptr - first);
  return true;
}

Status ParseLine(std::string_view line, std::size_t line_number, MapEntry* entry) {
  std::size_t position = 0;
  auto fail = [line_number](const char* what) {
    return Status::Error(ErrorCode::kParse,
                         "maps line " + std::to_string(line_number) + ": " + what);
  };

  std::string_view range = SkipSpaces(line, &position);
  std::size_t range_end = range.find(' ');
  if (range_end == std::string_view::npos) {
    return fail("missing permissions field");
  }
  std::string_view range_token = range.substr(0, range_end);

  std::size_t dash = range_token.find('-');
  if (dash == std::string_view::npos || dash == 0 || dash + 1 >= range_token.size()) {
    return fail("malformed address range");
  }
  std::uint64_t start = 0;
  std::uint64_t end = 0;
  std::size_t consumed = 0;
  if (!ParseUnsigned(range_token.substr(0, dash), 16, &start, &consumed) || consumed != dash) {
    return fail("malformed start address");
  }
  std::string_view end_text = range_token.substr(dash + 1);
  if (!ParseUnsigned(end_text, 16, &end, &consumed) || consumed != end_text.size()) {
    return fail("malformed end address");
  }
  if (end <= start) {
    return fail("empty or reversed address range");
  }

  position += range_end;
  std::string_view perms = SkipSpaces(line, &position);
  if (perms.size() < 4) {
    return fail("truncated permissions");
  }
  std::uint32_t prot = 0;
  if (perms[0] == 'r') {
    prot |= prot::kRead;
  } else if (perms[0] != '-') {
    return fail("invalid read permission");
  }
  if (perms[1] == 'w') {
    prot |= prot::kWrite;
  } else if (perms[1] != '-') {
    return fail("invalid write permission");
  }
  if (perms[2] == 'x') {
    prot |= prot::kExec;
  } else if (perms[2] != '-') {
    return fail("invalid execute permission");
  }
  if (perms[3] == 's') {
    prot |= prot::kShared;
  } else if (perms[3] != 'p') {
    return fail("invalid sharing permission");
  }
  position += 4;

  if (position < line.size() && line[position] != ' ') {
    return fail("permissions field is too long");
  }

  std::string_view offset_text = SkipSpaces(line, &position);
  std::size_t offset_end = offset_text.find(' ');
  if (offset_end == std::string_view::npos) {
    return fail("missing device field");
  }
  std::uint64_t offset = 0;
  if (!ParseUnsigned(offset_text.substr(0, offset_end), 16, &offset, &consumed) ||
      consumed != offset_end) {
    return fail("malformed offset");
  }
  position += offset_end;

  std::string_view device_text = SkipSpaces(line, &position);
  std::size_t device_end = device_text.find(' ');
  if (device_end == std::string_view::npos) {
    return fail("missing inode field");
  }
  std::string_view device_token = device_text.substr(0, device_end);
  std::size_t colon = device_token.find(':');
  if (colon == std::string_view::npos) {
    return fail("malformed device");
  }
  std::uint64_t major = 0;
  std::uint64_t minor = 0;
  std::string_view major_text = device_token.substr(0, colon);
  std::string_view minor_text = device_token.substr(colon + 1);
  if (!ParseUnsigned(major_text, 16, &major, &consumed) || consumed != major_text.size() ||
      !ParseUnsigned(minor_text, 16, &minor, &consumed) || consumed != minor_text.size() ||
      major > std::numeric_limits<std::uint32_t>::max() ||
      minor > std::numeric_limits<std::uint32_t>::max()) {
    return fail("malformed device");
  }
  position += device_end;

  std::string_view inode_text = SkipSpaces(line, &position);
  std::size_t inode_end = inode_text.find(' ');
  // A mapping with no path has no trailing space after the inode.
  std::string_view inode_token =
      inode_text.substr(0, inode_end == std::string_view::npos ? inode_text.size() : inode_end);
  std::uint64_t inode = 0;
  if (!ParseUnsigned(inode_token, 10, &inode, &consumed) || consumed != inode_token.size()) {
    return fail("malformed inode");
  }
  if (inode_end != std::string_view::npos) {
    position += inode_end;
  } else {
    position += inode_token.size();
  }

  std::string path;
  if (position < line.size()) {
    // Exactly one separator separates the inode from the path; preserve any
    // further leading spaces as part of the path.
    if (line[position] != ' ') {
      return fail("malformed path separator");
    }
    ++position;
    std::string_view path_view = line.substr(position);
    if (!path_view.empty() && path_view.back() == '\r') {
      path_view.remove_suffix(1);
    }
    path.assign(path_view);
  }

  entry->start = start;
  entry->end = end;
  entry->offset = offset;
  entry->inode = inode;
  entry->prot = prot;
  entry->device_major = static_cast<std::uint32_t>(major);
  entry->device_minor = static_cast<std::uint32_t>(minor);
  entry->path = std::move(path);
  return Status::Ok();
}

}  // namespace

Status Parse(std::string_view text, std::vector<MapEntry>* out) {
  if (out == nullptr) {
    return Status::Error(ErrorCode::kInvalidArgument, "out must not be NULL");
  }
  out->clear();
  std::size_t position = 0;
  std::size_t line_number = 0;
  while (position < text.size()) {
    ++line_number;
    std::size_t newline = text.find('\n', position);
    std::string_view line = text.substr(
        position, newline == std::string_view::npos ? std::string_view::npos : newline - position);
    if (!line.empty()) {
      MapEntry entry;
      Status status = ParseLine(line, line_number, &entry);
      if (!status.ok()) {
        return status;
      }
      out->push_back(std::move(entry));
    }
    if (newline == std::string_view::npos) {
      break;
    }
    position = newline + 1;
  }
  std::sort(out->begin(), out->end(),
            [](const MapEntry& left, const MapEntry& right) { return left.start < right.start; });
  return Status::Ok();
}

Result<std::vector<MapEntry>> Read(pid_t pid) {
  if (pid <= 0) {
    return Result<std::vector<MapEntry>>::Err(
        Status::Error(ErrorCode::kInvalidArgument, "pid must be a positive integer"));
  }
  std::string path = "/proc/" + std::to_string(pid) + "/maps";
  UniqueFd fd(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
  if (!fd.valid()) {
    return Result<std::vector<MapEntry>>::Err(
        Status::Error(ErrorCode::kIo, "open(" + path + ") failed: " + ErrnoMessage(errno)));
  }

  std::string contents;
  contents.reserve(64U * 1024U);
  char buffer[64U * 1024U];
  for (;;) {
    ssize_t got = ::read(fd.get(), buffer, sizeof(buffer));
    if (got > 0) {
      if (contents.size() + static_cast<std::size_t>(got) > kMaxMapsBytes) {
        return Result<std::vector<MapEntry>>::Err(
            Status::Error(ErrorCode::kIo, path + " exceeds the 16 MiB parse limit"));
      }
      contents.append(buffer, static_cast<std::size_t>(got));
      continue;
    }
    if (got == 0) {
      break;
    }
    if (errno == EINTR) {
      continue;
    }
    return Result<std::vector<MapEntry>>::Err(
        Status::Error(ErrorCode::kIo, "read(" + path + ") failed: " + ErrnoMessage(errno)));
  }

  std::vector<MapEntry> entries;
  Status status = Parse(contents, &entries);
  if (!status.ok()) {
    return Result<std::vector<MapEntry>>::Err(std::move(status));
  }
  return Result<std::vector<MapEntry>>::Ok(std::move(entries));
}

const MapEntry* Find(const std::vector<MapEntry>& maps, std::uint64_t address) {
  auto it = std::upper_bound(
      maps.begin(), maps.end(), address,
      [](std::uint64_t value, const MapEntry& entry) { return value < entry.start; });
  if (it == maps.begin()) {
    return nullptr;
  }
  --it;
  if (address >= it->start && address < it->end) {
    return &*it;
  }
  return nullptr;
}

bool RangeCovered(const std::vector<MapEntry>& maps, std::uint64_t start, std::uint64_t end) {
  if (end < start) {
    return false;
  }
  if (end == start) {
    return true;
  }
  const MapEntry* entry = Find(maps, start);
  return entry != nullptr && end <= entry->end;
}

bool ContainsExecutable(const std::vector<MapEntry>& maps, std::uint64_t address) {
  const MapEntry* entry = Find(maps, address);
  return entry != nullptr && (entry->prot & prot::kExec) != 0;
}

}  // namespace tinydbg::maps
