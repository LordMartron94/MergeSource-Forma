#pragma once

#include <nexus.h>
#include <echo.h>

#include "../forma.h"

static int f_test_failures = 0;

#define F_TEST_REQUIRE(condition)                                                                                                                    \
  do {                                                                                                                                               \
    if (!(condition)) {                                                                                                                              \
      (void)nexus_stdio_stderr_write_formatted("%s:%d: %s\n", __FILE__, __LINE__, #condition);                                                       \
      f_test_failures++;                                                                                                                             \
    }                                                                                                                                                \
  } while (0)

static NEXUS_MAYBE_UNUSED void f_test_error_report(NexusError *error, const char *file, int line) {
  char text[1024];

  (void)nexus_program_errors_error_print(error, text, NEXUS_SIZEOF(text));
  (void)nexus_stdio_stderr_write_formatted("%s:%d: %s\n", file, line, text);
  f_test_failures++;
}

/* Reports a failed call. */
#define F_TEST_OK(call)                                                                                                                              \
  do {                                                                                                                                               \
    NexusError *f_test_error = (call);                                                                                                               \
                                                                                                                                                     \
    if (f_test_error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {                                                                                          \
      f_test_error_report(f_test_error, __FILE__, __LINE__);                                                                                         \
    }                                                                                                                                                \
  } while (0)

static NEXUS_MAYBE_UNUSED void f_test_failure_check(NexusError *error, NexusErrorCode expected, const char *file, int line) {
  if (error->code == expected) {
    return;
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    f_test_error_report(error, file, line);
  } else {
    (void)nexus_stdio_stderr_write_formatted("%s:%d: succeeded, but should have failed\n", file, line);
    f_test_failures++;
  }
}

/* Requires that a call fails with this code. */
#define F_TEST_FAILS(call, expected) f_test_failure_check((call), (expected), __FILE__, __LINE__)

typedef struct FTestRuntime {
  EchoRuntime  *echo;
  FormaRuntime *runtime;
} FTestRuntime;

static NEXUS_MAYBE_UNUSED FTestRuntime f_test_runtime_create(void) {
  FTestRuntime test = {NULL, NULL};

  F_TEST_OK(echo_runtime_create(NULL, &test.echo));
  test.runtime = forma_runtime_create(test.echo, NULL);

  return test;
}

static NEXUS_MAYBE_UNUSED void f_test_runtime_destroy(FTestRuntime test) {
  forma_runtime_destroy(test.runtime);
  F_TEST_OK(echo_runtime_close(test.echo));
  echo_runtime_destroy(test.echo);
}

/* Registers source text, which every test uses to state its types. */
static NEXUS_MAYBE_UNUSED FormaTypeDefinitionID f_test_type(FormaRuntime *runtime, const char *name) {
  FormaTypeDefinitionID type = 0U;

  F_TEST_REQUIRE(forma_runtime_type_definition_id_find(runtime, name, &type));

  return type;
}

/* The ID of a field's type, which for a list is the list type. */
static NEXUS_MAYBE_UNUSED FormaField f_test_field(FormaRuntime *runtime, FormaTypeDefinitionID type, const char *path) {
  FormaField field = {0U, 0U, 0U};

  F_TEST_OK(forma_field_resolve(runtime, type, path, &field));

  return field;
}

/* A path in the test's own directory, with anything left there removed. */
static NEXUS_MAYBE_UNUSED const char *f_test_path(const char *name, NexusPath *path) {
  NexusPath journal;

  *path = nexus_filesystem_path_create(FORMA_TEST_DIRECTORY);
  nexus_filesystem_path_join(path, name);
  F_TEST_OK(nexus_filesystem_file_delete(path));

  journal = *path;
  nexus_memory_bytes_copy(".journal", journal.buffer + journal.path_length, 9U);
  journal.path_length += 8U;
  F_TEST_OK(nexus_filesystem_file_delete(&journal));

  return path->buffer;
}
