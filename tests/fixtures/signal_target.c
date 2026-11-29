#include <signal.h>
#include <stdio.h>

#include "fixture_common.h"

static volatile sig_atomic_t g_received;

static void handle_signal(int signal_number) { g_received = signal_number; }

int main(void) {
  struct sigaction action = {0};
  action.sa_handler = handle_signal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;
  sigaction(SIGUSR1, &action, NULL);

  raise(SIGUSR1);
  printf("after signal %d\n", (int)g_received);
  return 0;
}
