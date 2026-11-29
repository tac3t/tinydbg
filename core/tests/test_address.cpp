#include "doctest.h"

#include <cstdint>

#include "address.h"

TEST_CASE("canonical user addresses") {
  CHECK(tinydbg::IsCanonicalUserAddress(0));
  CHECK(tinydbg::IsCanonicalUserAddress(0x400000));
  CHECK(tinydbg::IsCanonicalUserAddress(0x00007FFFFFFFFFFFULL));
  CHECK_FALSE(tinydbg::IsCanonicalUserAddress(0x0100000000000000ULL));
  CHECK_FALSE(tinydbg::IsCanonicalUserAddress(0xFFFF800000000000ULL));
  CHECK_FALSE(tinydbg::IsCanonicalUserAddress(0xFFFFFFFFFFFFFFFFULL));
}

TEST_CASE("checked address addition") {
  std::uint64_t end = 0;
  CHECK(tinydbg::CheckedAdd(0x1000, 0x1000, &end));
  CHECK(end == 0x2000);
  CHECK_FALSE(tinydbg::CheckedAdd(UINT64_MAX, 1, &end));
  CHECK(tinydbg::CheckedAdd(UINT64_MAX, 0, &end));
  CHECK(end == UINT64_MAX);
}

TEST_CASE("valid user ranges") {
  CHECK(tinydbg::ValidUserRange(0x400000, 0));
  CHECK(tinydbg::ValidUserRange(0x400000, 16));
  CHECK_FALSE(tinydbg::ValidUserRange(UINT64_MAX, 2));
  CHECK_FALSE(tinydbg::ValidUserRange(0x0100000000000000ULL, 1));
  CHECK(tinydbg::ValidUserRange(0x00FFFFFFFFFFFFFFULL, 1));
}
