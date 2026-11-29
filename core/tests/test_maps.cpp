#include "doctest.h"

#include <cstdint>
#include <string>
#include <vector>

#include "maps_linux.h"

using tinydbg::maps::MapEntry;
using tinydbg::maps::Parse;

TEST_CASE("parse a typical /proc/maps snapshot") {
  const std::string text =
      "00400000-00401000 r-xp 00000000 08:01 1234 /tmp/a b\n"
      "00600000-00601000 rw-p 00001000 08:01 1234 /tmp/a b\n"
      "7ffffffde000-7ffffffff000 rw-p 00000000 00:00 0 [stack]\n"
      "ffffffffff600000-ffffffffff601000 --xp 00000000 00:00 0 [vsyscall]\n";
  std::vector<MapEntry> maps;
  CHECK(Parse(text, &maps).ok());
  REQUIRE(maps.size() == 4);

  CHECK(maps[0].start == 0x00400000);
  CHECK(maps[0].end == 0x00401000);
  CHECK(maps[0].offset == 0);
  CHECK(maps[0].inode == 1234);
  CHECK(maps[0].device_major == 8);
  CHECK(maps[0].device_minor == 1);
  CHECK(maps[0].prot == (tinydbg::maps::prot::kRead | tinydbg::maps::prot::kExec));
  CHECK(maps[0].path == "/tmp/a b");

  CHECK(maps[1].offset == 0x1000);
  CHECK(maps[1].prot == (tinydbg::maps::prot::kRead | tinydbg::maps::prot::kWrite));

  CHECK(maps[2].path == "[stack]");
  CHECK(maps[2].prot == (tinydbg::maps::prot::kRead | tinydbg::maps::prot::kWrite));

  CHECK(maps[3].start == 0xffffffffff600000ULL);
  CHECK(maps[3].prot == tinydbg::maps::prot::kExec);

  CHECK(tinydbg::maps::ContainsExecutable(maps, 0x00400000));
  CHECK_FALSE(tinydbg::maps::ContainsExecutable(maps, 0x00600000));
  CHECK(tinydbg::maps::RangeCovered(maps, 0x00400000, 0x00401000));
  CHECK_FALSE(tinydbg::maps::RangeCovered(maps, 0x00400000, 0x00402000));
}

TEST_CASE("maps entries are sorted and searchable") {
  const std::string text =
      "1000-2000 r--p 00000000 00:00 0\n"
      "0000-1000 r-xp 00000000 00:00 0 /bin/x\n";
  std::vector<MapEntry> maps;
  REQUIRE(Parse(text, &maps).ok());
  REQUIRE(maps.size() == 2);
  CHECK(maps[0].start == 0);
  CHECK(maps[1].start == 0x1000);
  CHECK(maps[0].path == "/bin/x");
  CHECK(tinydbg::maps::Find(maps, 0x500) == &maps[0]);
  CHECK(tinydbg::maps::Find(maps, 0x1000) == &maps[1]);
  CHECK(tinydbg::maps::Find(maps, 0x2000) == nullptr);
  CHECK(tinydbg::maps::Find(maps, 0xFFFFFFFFFFFFFFFFULL) == nullptr);
}

TEST_CASE("anonymous mappings have an empty path") {
  const std::string text = "00000000-00001000 rw-p 00000000 00:00 0\n";
  std::vector<MapEntry> maps;
  REQUIRE(Parse(text, &maps).ok());
  REQUIRE(maps.size() == 1);
  CHECK(maps[0].path.empty());
}

TEST_CASE("malformed maps lines are rejected") {
  std::vector<MapEntry> maps;
  CHECK_FALSE(Parse("not a maps line\n", &maps).ok());
  CHECK_FALSE(Parse("1000-2000 rw-p\n", &maps).ok());
  CHECK_FALSE(Parse("2000-1000 rw-p 00000000 00:00 0\n", &maps).ok());
  CHECK_FALSE(Parse("1000-zzzz rw-p 00000000 00:00 0\n", &maps).ok());
  CHECK_FALSE(Parse("1000-2000 rwxq 00000000 00:00 0\n", &maps).ok());
  CHECK_FALSE(Parse("1000-2000 rwxpp 00000000 00:00 0\n", &maps).ok());
  CHECK_FALSE(Parse("1000-2000 rw-p 00000000 00-00 0\n", &maps).ok());
}

TEST_CASE("empty maps input is valid") {
  std::vector<MapEntry> maps;
  CHECK(Parse("", &maps).ok());
  CHECK(maps.empty());
  CHECK(Parse("\n\n", &maps).ok());
  CHECK(maps.empty());
}

TEST_CASE("maps parser survives deterministic random input") {
  std::uint64_t state = 0x9E3779B97F4A7C15ULL;
  for (int iteration = 0; iteration < 20000; ++iteration) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    const std::size_t length = static_cast<std::size_t>(state % 64U);
    std::string text;
    text.reserve(length);
    for (std::size_t index = 0; index < length; ++index) {
      state ^= state << 13;
      state ^= state >> 7;
      state ^= state << 17;
      text.push_back(static_cast<char>(state & 0xFFU));
    }
    std::vector<MapEntry> maps;
    (void)Parse(text, &maps);
  }
  CHECK(true);
}
