#include <stdio.h>

#include "fixture_common.h"

__attribute__((noinline)) int pie_work(int value) { return value + 1; }

int main(void) {
  printf("pie=%d\n", pie_work(41));
  return 0;
}
