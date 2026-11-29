#include "error.h"

#include <sstream>
#include <system_error>

namespace tinydbg {

std::string ErrnoMessage(int error_number) {
  std::error_code ec(error_number, std::generic_category());
  std::ostringstream out;
  out << ec.message() << " (errno " << error_number << ")";
  return out.str();
}

std::string HexAddress(std::uint64_t address) {
  std::ostringstream out;
  out << "0x" << std::hex << address;
  return out.str();
}

}  // namespace tinydbg
