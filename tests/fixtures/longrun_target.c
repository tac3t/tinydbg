#include <signal.h>
#include <sys/prctl.h>
#include <unistd.h>

#include "fixture_common.h"

#ifdef PR_SET_PTRACER
/* Run before the pidfile constructor so an attach test that waits for the
 * pidfile knows PR_SET_PTRACER has already been applied.  This is an explicit
 * opt-in by the test target; it does not change system ptrace policy. */
__attribute__((constructor(101))) static void tdbg_allow_ptrace(void) {
  prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
}
#endif

int main(void) {
  for (;;) {
    pause();
  }
  return 0;
}
