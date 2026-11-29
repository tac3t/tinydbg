#include "fixture_common.h"

int main(void) {
  volatile int* invalid = (volatile int*)0;
  *invalid = 1;
  return 0;
}
