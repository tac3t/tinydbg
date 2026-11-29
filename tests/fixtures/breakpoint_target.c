#include <stdio.h>

#include "fixture_common.h"

volatile int g_counter;
unsigned char g_buffer[64] = {
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
    0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
};

__attribute__((noinline)) int tick(int amount) {
  g_counter += amount;
  return g_counter;
}

int main(void) {
  int total = 0;
  for (int i = 1; i <= 3; ++i) {
    total += tick(i);
  }
  fprintf(stdout, "total=%d\n", total);
  return 0;
}
