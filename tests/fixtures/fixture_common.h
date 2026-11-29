/*
 * Shared test-fixture helper.  When TINYDBG_TEST_PIDFILE is set, the process
 * writes its pid into that file from a constructor so integration tests can
 * verify cleanup after the debugger exits.  This is test-only behavior.
 */
#ifndef TINYDBG_FIXTURE_COMMON_H_
#define TINYDBG_FIXTURE_COMMON_H_

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void tdbg_fixture_write_pidfile(void) __attribute__((constructor));
static void tdbg_fixture_write_pidfile(void) {
  const char* path = getenv("TINYDBG_TEST_PIDFILE");
  if (path == NULL || path[0] == '\0') {
    return;
  }
  FILE* file = fopen(path, "w");
  if (file == NULL) {
    return;
  }
  fprintf(file, "%ld\n", (long)getpid());
  fclose(file);
}

#endif  /* TINYDBG_FIXTURE_COMMON_H_ */
