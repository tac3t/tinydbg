#include <unistd.h>

#include "fixture_common.h"

__attribute__((noinline)) void exec_never_called(void) {
  for (;;) {
    pause();
  }
}

int main(void) {
  execl("/bin/true", "true", (char*)0);
  return 127;
}
