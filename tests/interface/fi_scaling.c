#include <nexus.h>
#include <echo.h>

#include <forma_interface.h>

/*
Checks that compile time grows linearly with the number of declarations.
  forma_interface_scaling <directory> [declarations]
The workload is two modules: Base exports N types, and Scaling imports all of them, declares N types of its own and repeats
the name of one in every twenty, so that every name lookup, every import check and the sorting of the diagnostics grow with N.
It compiles N and then 4N declarations seven times each and compares the medians. The exit status is 1 when the ratio of
4N to N is 6 or more: linear growth gives 4, and 6 leaves room for noise and for the cost of a larger working set.
Peak memory is read from /proc/self/status, so it is reported on Linux only.
One compilation per size is run first and not timed, so that both sizes are measured with a warm allocator.
The default N is 5000. The ratio depends on N: measured on one machine in a Release build it was 4.3 at 2500, 3.9 at 5000, 4.3 at
10000 and between 5.5 and 6.5 at 20000, so a larger N can fail the check. A CPU profile of repeated compilations at 20000 and
80000 declarations showed the time of this library's own passes and of the Logos accessors that they call growing by 3.9 to 4.0,
and the Logos lexer and parser functions growing by 4.4 to 7.7. The cause of that growth inside Logos was not investigated.
*/

#define FI_SCALING_DECLARATIONS_DEFAULT 5000U
#define FI_SCALING_RUNS                 7U
#define FI_SCALING_RATIO_LIMIT          6.0

static int32 fi_scaling_duration_compare(const void *left, const void *right, void *user_data) {
  const int64 a = *(const int64 *)left;
  const int64 b = *(const int64 *)right;

  (void)user_data;

  if (a < b) {
    return -1;
  }

  return a > b ? 1 : 0;
}

/* The peak resident memory of the process in KiB, or zero where the system does not tell. */
static uint_large fi_scaling_peak_rss_get(void) {
  NexusPath        path = nexus_filesystem_path_create("/proc/self/status");
  NexusFileHandle *handle;
  char             text[8192];
  uint_large       length = 0U;
  uint_large       i;
  boolean          reached_eof;
  NexusError      *error;

  error = nexus_filesystem_file_open(&path, NFM_READ_BINARY, &handle);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return 0U;
  }

  error = nexus_filesystem_file_read(handle, (byte *)text, NEXUS_SIZEOF(text) - 1U, &length, &reached_eof);
  (void)nexus_filesystem_file_close(handle);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return 0U;
  }

  text[length] = '\0';

  for (i = 0U; i + 6U < length; i++) {
    if (nexus_strings_string_starts_with(&text[i], "VmHWM:") && (i == 0U || text[i - 1U] == '\n')) {
      uint_large value = 0U;

      for (i += 6U; text[i] == ' ' || text[i] == '\t'; i++) {
      }

      for (; text[i] >= '0' && text[i] <= '9'; i++) {
        value = (value * 10U) + (uint_large)(text[i] - '0');
      }

      return value;
    }
  }

  return 0U;
}

/* Writes the two modules of the workload for a number of declarations. */
static void fi_scaling_files_write(const char *directory, uint32 declarations) {
  NexusStringBuilder base    = nexus_strings_string_builder_create_growable((uint_large)declarations * 48U);
  NexusStringBuilder scaling = nexus_strings_string_builder_create_growable((uint_large)declarations * 64U);
  char               path_text[512];
  NexusStringBuilder path_builder;
  NexusPath          path;
  NexusError        *error;
  uint32             i;

  (void)nexus_strings_string_builder_append(&base, "module Base;\n");
  (void)nexus_strings_string_builder_append(&scaling, "module Scaling;\n\nfrom Base import {\n");

  for (i = 0U; i < declarations; i++) {
    (void)nexus_strings_string_builder_append_formatted(&base, "export type b%u {kind: unsigned, bits: 8};\n", (unsigned int)i);
    (void)nexus_strings_string_builder_append_formatted(&scaling, "  b%u%s\n", (unsigned int)i, i + 1U < declarations ? "," : "");
  }

  (void)nexus_strings_string_builder_append(&scaling, "};\n\n");

  for (i = 0U; i < declarations; i++) {
    /* Every twentieth declaration repeats the name of the first, which is one diagnostic that is sorted with all the others. */
    (void)nexus_strings_string_builder_append_formatted(&scaling, "export type d%u {kind: unsigned, bits: 8};\n", (i % 20U == 19U ? 0U : i));
  }

  path_builder = nexus_strings_string_builder_create_fixed(path_text, NEXUS_SIZEOF(path_text));
  (void)nexus_strings_string_builder_append_formatted(&path_builder, "%s/Base.fidl", directory);
  path  = nexus_filesystem_path_create(path_text);
  error = nexus_filesystem_text_write(&path, nexus_strings_string_builder_string_get(&base), nexus_strings_string_builder_length_get(&base));
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "the Base module could not be written");
  path_builder = nexus_strings_string_builder_create_fixed(path_text, NEXUS_SIZEOF(path_text));
  (void)nexus_strings_string_builder_append_formatted(&path_builder, "%s/Scaling.fidl", directory);
  path  = nexus_filesystem_path_create(path_text);
  error = nexus_filesystem_text_write(&path, nexus_strings_string_builder_string_get(&scaling), nexus_strings_string_builder_length_get(&scaling));
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "the Scaling module could not be written");
  nexus_strings_string_builder_destroy(&base);
  nexus_strings_string_builder_destroy(&scaling);
}

/* Compiles the workload seven times and returns the median in nanoseconds; the diagnostics are counted once to prove the work was done. */
static int64 fi_scaling_median_measure(FormaInterfaceRuntime *runtime, const char *directory, uint32 declarations, uint32 *out_diagnostics) {
  FormaInterfaceDescription  description = forma_interface_compilation_description_default();
  const char                *roots[1];
  FormaInterfaceCompilation *compilation;
  NexusTime                  start;
  NexusDuration              elapsed;
  NexusDataArray             view;
  int64                      samples[FI_SCALING_RUNS];
  NexusError                *error;
  uint32                     run;

  fi_scaling_files_write(directory, declarations);
  roots[0]                            = directory;
  description.module                  = "Scaling";
  description.roots                   = roots;
  description.root_count              = 1U;
  description.limits.diagnostic_count = declarations + 16U;

  /* One compilation that is not timed, so that both sizes are measured with a warm allocator and warm file caches. */
  error = forma_interface_compilation_create(runtime, &description, &compilation);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "the workload could not be compiled");
  *out_diagnostics = forma_interface_compilation_diagnostic_count_get(compilation);
  forma_interface_compilation_destroy(compilation);

  for (run = 0U; run < FI_SCALING_RUNS; run++) {
    start = nexus_time_get_monotonic();
    error = forma_interface_compilation_create(runtime, &description, &compilation);

    elapsed = nexus_time_duration_between(start, nexus_time_get_monotonic());
    NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "the workload could not be compiled");
    samples[run] = elapsed.nanoseconds;

    forma_interface_compilation_destroy(compilation);
  }

  view = nexus_data_array_view_create(samples, NEXUS_SIZEOF(samples[0]), FI_SCALING_RUNS);
  nexus_data_array_sort(&view, fi_scaling_duration_compare, NULL);

  return samples[FI_SCALING_RUNS / 2U];
}

int main(int argument_count, char **arguments) {
  FormaInterfaceRuntime *runtime;
  EchoRuntime           *echo;
  NexusError            *error;
  uint32                 declarations = FI_SCALING_DECLARATIONS_DEFAULT;
  uint32                 diagnostics_small;
  uint32                 diagnostics_large;
  int64                  median_small;
  int64                  median_large;
  uint_large             rss_small;
  uint_large             rss_large;
  double                 ratio;

  if (argument_count < 2) {
    (void)nexus_stdio_stderr_write_cstring("usage: forma_interface_scaling <directory> [declarations]\n");

    return 2;
  }

  if (argument_count >= 3) {
    error = nexus_strings_string_to_uint32(arguments[2], &declarations);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || declarations == 0U) {
      (void)nexus_stdio_stderr_write_cstring("forma_interface_scaling: the number of declarations must be a positive integer\n");

      return 2;
    }
  }

  error = echo_runtime_create(NULL, &echo);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "echo_runtime_create failed");
  runtime = forma_interface_runtime_create(echo, NULL);

  median_small = fi_scaling_median_measure(runtime, arguments[1], declarations, &diagnostics_small);
  rss_small    = fi_scaling_peak_rss_get();
  median_large = fi_scaling_median_measure(runtime, arguments[1], declarations * 4U, &diagnostics_large);
  rss_large    = fi_scaling_peak_rss_get();
  ratio        = (double)median_large / (double)median_small;

  (void)nexus_stdio_stdout_write_formatted("%-14s %12s %14s %12s\n", "declarations", "median ms", "peak RSS KiB", "diagnostics");
  (void)nexus_stdio_stdout_write_formatted("%-14u %12.3f %14llu %12u\n", (unsigned int)declarations, (double)median_small / 1000000.0,
                                           (unsigned long long)rss_small, (unsigned int)diagnostics_small);
  (void)nexus_stdio_stdout_write_formatted("%-14u %12.3f %14llu %12u\n", (unsigned int)(declarations * 4U), (double)median_large / 1000000.0,
                                           (unsigned long long)rss_large, (unsigned int)diagnostics_large);
  (void)nexus_stdio_stdout_write_formatted("ratio 4N/N = %.2f (limit %.1f)\n", ratio, FI_SCALING_RATIO_LIMIT);

  forma_interface_runtime_destroy(runtime);
  error = echo_runtime_close(echo);
  NEXUS_PROGRAM_ASSERT_ALWAYS(error->code == GLOBAL_NEXUS_ERROR_SUCCESS, "echo_runtime_close failed");
  echo_runtime_destroy(echo);

  return ratio < FI_SCALING_RATIO_LIMIT ? 0 : 1;
}
