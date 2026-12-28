#include <nexus.h>
#include <echo.h>

#include "../forma.h"
#include "./f_benchmark.h"

/* Forma against a plain array of structs, which is the least any store could cost. */

typedef struct Particle {
  uint32 identifier;
  real32 position[3];
  real32 velocity[3];
  uint8  alive;
  real64 energy;
} Particle;

static const char *const f_benchmark_type =
    "struct Particle { uint32_t identifier; float position[3]; float velocity[3]; uint8_t alive; double energy; };";

/* Keeps the compiler from dropping work whose result nothing else reads. */
static volatile real64 f_benchmark_sink;

#define F_BENCHMARK_TIME(operation, store, setup, work, teardown)                                                                                    \
  do {                                                                                                                                               \
    real64 best = 1.0e30;                                                                                                                            \
    int    round;                                                                                                                                    \
                                                                                                                                                     \
    for (round = 0; round < F_BENCHMARK_ROUNDS; round++) {                                                                                           \
      NexusTime start;                                                                                                                               \
      real64    elapsed;                                                                                                                             \
                                                                                                                                                     \
      setup;                                                                                                                                         \
      start = nexus_time_get_monotonic();                                                                                                            \
      work;                                                                                                                                          \
      elapsed = (real64)nexus_time_duration_between(start, nexus_time_get_monotonic()).nanoseconds / 1.0e6;                                          \
      teardown;                                                                                                                                      \
      best = elapsed < best ? elapsed : best;                                                                                                        \
    }                                                                                                                                                \
                                                                                                                                                     \
    (void)nexus_stdio_stdout_write_formatted(F_BENCHMARK_LINE, (operation), (store), best);                                                          \
  } while (0)

static void f_benchmark_check(NexusError *error) {
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }
}

static void f_benchmark_move(Particle *particles, uint32 count) {
  uint32 i;

  for (i = 0U; i < count; i++) {
    particles[i].position[0] += particles[i].velocity[0] * F_BENCHMARK_STEP;
    particles[i].position[1] += particles[i].velocity[1] * F_BENCHMARK_STEP;
    particles[i].position[2] += particles[i].velocity[2] * F_BENCHMARK_STEP;
  }
}

static real64 f_benchmark_sum(const Particle *particles, uint32 count) {
  real64 sum = 0.0;
  uint32 i;

  for (i = 0U; i < count; i++) {
    sum += particles[i].energy + (real64)particles[i].position[0];
  }

  return sum;
}

/* The same kind of memory a document's segments are, so that page sizes do not favour either side. */
static void *f_benchmark_map(uint_large size, uint_large *out_mapped_size) {
  void *memory = NULL;

  f_benchmark_check(nexus_memory_map(NULL, size, NMP_READ_WRITE, NMS_PRIVATE, &memory, out_mapped_size));

  return memory;
}

/* The durable way to replace a file with a buffer, as a program without Forma would write it. */
static void f_benchmark_file_replace(const NexusPath *temporary, const NexusPath *path, const byte *bytes, uint_large size) {
  NexusFileHandle *file;

  f_benchmark_check(nexus_filesystem_file_open(temporary, NFM_WRITE_BINARY, &file));
  f_benchmark_check(nexus_filesystem_file_write_at(file, bytes, size, 0U));
  f_benchmark_check(nexus_filesystem_file_sync(file));
  f_benchmark_check(nexus_filesystem_file_close(file));
  f_benchmark_check(nexus_filesystem_path_rename(temporary, path));

  {
    NexusPath directory = nexus_filesystem_path_create(".");

    f_benchmark_check(nexus_filesystem_directory_sync(&directory));
  }
}

static void f_benchmark_raw(const Particle *source, const uint32 *order) {
  const uint_large size = (uint_large)F_BENCHMARK_RECORDS * NEXUS_SIZEOF(Particle);
  uint_large       particles_mapped;
  uint_large       buffer_mapped;
  Particle        *particles = (Particle *)f_benchmark_map(size, &particles_mapped);
  byte            *buffer    = (byte *)f_benchmark_map(size, &buffer_mapped);
  NexusPath        path      = nexus_filesystem_path_create("f_benchmark_raw.bin");
  NexusPath        temporary = nexus_filesystem_path_create("f_benchmark_raw.tmp");
  uint32           i;

  {
    Particle  *built  = NULL;
    uint_large mapped = 0U;

    F_BENCHMARK_TIME(
        "build from structs", "raw C", (void)0,
        {
          built = (Particle *)f_benchmark_map(size, &mapped);
          nexus_memory_bytes_copy(source, built, size);
        },
        f_benchmark_check(nexus_memory_unmap(built, mapped)));
  }

  nexus_memory_bytes_copy(source, particles, size);
  F_BENCHMARK_TIME("read all, two fields", "raw C", (void)0, f_benchmark_sink = f_benchmark_sum(particles, F_BENCHMARK_RECORDS), (void)0);
  F_BENCHMARK_TIME("update all, three fields", "raw C", (void)0, f_benchmark_move(particles, F_BENCHMARK_RECORDS), (void)0);
  F_BENCHMARK_TIME(
      "read at random", "raw C", (void)0,
      {
        real64 sum = 0.0;

        for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
          sum += particles[order[i]].energy;
        }

        f_benchmark_sink = sum;
      },
      (void)0);
  F_BENCHMARK_TIME("to a memory buffer", "raw C", (void)0, nexus_memory_bytes_copy(particles, buffer, size), (void)0);
  F_BENCHMARK_TIME("save to a new file, durable", "raw C", (void)0, f_benchmark_file_replace(&temporary, &path, (const byte *)particles, size),
                   (void)0);
  F_BENCHMARK_TIME("change one record, durable", "raw C, rewrite", particles[0].energy += 1.0,
                   f_benchmark_file_replace(&temporary, &path, (const byte *)particles, size), (void)0);
  {
    NexusFileHandle *file;

    f_benchmark_check(nexus_filesystem_file_open(&path, NFM_READ_BINARY_PLUS, &file));
    F_BENCHMARK_TIME(
        "change one record, durable", "raw C, in place", particles[0].energy += 1.0,
        {
          f_benchmark_check(nexus_filesystem_file_write_at(file, (const byte *)particles, NEXUS_SIZEOF(Particle), 0U));
          f_benchmark_check(nexus_filesystem_file_sync(file));
        },
        (void)0);
    f_benchmark_check(nexus_filesystem_file_close(file));
  }

  {
    byte      *opened = NULL;
    uint_large mapped = 0U;

    /* Into fresh memory, as a program that has just started would, and as Marshal does. */
    F_BENCHMARK_TIME(
        "open a file and read all", "raw C", (void)0,
        {
          NexusFileHandle *file;
          uint_large       read = 0U;

          opened = (byte *)f_benchmark_map(size, &mapped);
          f_benchmark_check(nexus_filesystem_file_open(&path, NFM_READ_BINARY, &file));
          f_benchmark_check(nexus_filesystem_file_read_at(file, opened, size, 0U, &read));
          f_benchmark_check(nexus_filesystem_file_close(file));
          f_benchmark_sink = f_benchmark_sum((const Particle *)(const void *)opened, F_BENCHMARK_RECORDS);
        },
        f_benchmark_check(nexus_memory_unmap(opened, mapped)));
  }

  {
    byte      *view   = NULL;
    uint_large mapped = 0U;

    /* Mapped, so that plain C has the same zero-copy path as the libraries. */
    F_BENCHMARK_TIME(
        "open a file and read all", "raw C, mapped", (void)0,
        {
          NexusFileHandle *file;
          void            *memory = NULL;

          f_benchmark_check(nexus_filesystem_file_open(&path, NFM_READ_BINARY, &file));
          f_benchmark_check(nexus_memory_map(file, size, NMP_READ_WRITE, NMS_PRIVATE, &memory, &mapped));
          f_benchmark_check(nexus_filesystem_file_close(file));
          view             = (byte *)memory;
          f_benchmark_sink = f_benchmark_sum((const Particle *)memory, F_BENCHMARK_RECORDS);
        },
        f_benchmark_check(nexus_memory_unmap(view, mapped)));
  }

  f_benchmark_check(nexus_filesystem_file_delete(&path));
  {
    byte      *loaded = NULL;
    uint_large mapped = 0U;

    F_BENCHMARK_TIME(
        "from a memory buffer", "raw C", (void)0,
        {
          loaded = (byte *)f_benchmark_map(size, &mapped);
          nexus_memory_bytes_copy(buffer, loaded, size);
        },
        f_benchmark_check(nexus_memory_unmap(loaded, mapped)));
  }

  f_benchmark_check(nexus_memory_unmap(buffer, buffer_mapped));
  f_benchmark_check(nexus_memory_unmap(particles, particles_mapped));
}

static real64 f_benchmark_document_sum(const FormaHandle *handle, FormaTypeDefinitionID type) {
  const void *records = NULL;
  real64      sum     = 0.0;
  uint32      first   = 0U;
  uint32      run;

  while ((run = forma_table_span_get(handle, type, first, &records)) > 0U) {
    sum += f_benchmark_sum((const Particle *)records, run);
    first += run;
  }

  return sum;
}

static void f_benchmark_document_move(FormaHandle *handle, FormaTypeDefinitionID type) {
  void  *records = NULL;
  uint32 first   = 0U;
  uint32 run;

  while ((run = forma_table_span_edit(handle, type, first, &records)) > 0U) {
    f_benchmark_move((Particle *)records, run);
    first += run;
  }
}

static FormaHandle *f_benchmark_document_build(FormaRuntime *runtime, FormaTypeDefinitionID type, const Particle *source) {
  FormaHandle *handle = forma_handle_create(runtime);
  uint32       first  = 0U;

  f_benchmark_check(forma_table_records_append(handle, type, source, F_BENCHMARK_RECORDS, &first));

  return handle;
}

static void f_benchmark_open(FormaRuntime *runtime, const char *operation, const char *store, const char *path, FormaVerificationLevel level,
                             FormaTypeDefinitionID type) {
  FormaOpenDescriptor descriptor = {FOM_READ, FVL_FULL, FALSE};
  FormaHandle        *handle     = NULL;

  descriptor.verification = level;

  F_BENCHMARK_TIME(
      operation, store, (void)0,
      {
        f_benchmark_check(forma_handle_open(runtime, path, &descriptor, &handle));

        if (type != 0U) {
          f_benchmark_sink = f_benchmark_document_sum(handle, type);
        }
      },
      forma_handle_destroy(handle));
}

static void f_benchmark_forma(EchoRuntime *echo, const Particle *source, const uint32 *order) {
  FormaRuntime         *runtime = forma_runtime_create(echo, NULL);
  FormaRuntime         *changed;
  FormaTypeDefinitionID type = 0U;
  FormaTypeDefinitionID later;
  FormaHandle          *handle;
  FormaHandle          *other = NULL;
  byte                 *image;
  Particle             *out;
  uint_large            size;
  NexusPath             path = nexus_filesystem_path_create("f_benchmark.forma");
  NexusStringBuilder    text;
  uint32                index = 0U;
  uint32                i;

  f_benchmark_check(forma_parser_declarations_register(runtime, f_benchmark_type, NULL));
  NEXUS_PROGRAM_ASSERT_ALWAYS(forma_runtime_type_definition_id_find(runtime, "Particle", &type), "Particle is registered");

  F_BENCHMARK_TIME("build from structs", "Forma, bulk", (void)0, handle = f_benchmark_document_build(runtime, type, source),
                   forma_handle_destroy(handle));
  F_BENCHMARK_TIME(
      "build from structs", "Forma, record by record", handle = forma_handle_create(runtime),
      {
        for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
          f_benchmark_check(forma_table_record_append(handle, type, &index));
          *(Particle *)forma_table_record_edit(handle, type, index) = source[i];
        }
      },
      forma_handle_destroy(handle));

  handle = f_benchmark_document_build(runtime, type, source);

  F_BENCHMARK_TIME("read all, two fields", "Forma, spans", (void)0, f_benchmark_sink = f_benchmark_document_sum(handle, type), (void)0);
  F_BENCHMARK_TIME(
      "read all, two fields", "Forma, record by record", (void)0,
      {
        real64 sum = 0.0;

        for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
          const Particle *particle = (const Particle *)forma_table_record_get(handle, type, i);

          sum += particle->energy + (real64)particle->position[0];
        }

        f_benchmark_sink = sum;
      },
      (void)0);
  F_BENCHMARK_TIME("update all, three fields", "Forma, spans", (void)0, f_benchmark_document_move(handle, type), (void)0);
  F_BENCHMARK_TIME(
      "read at random", "Forma, view", (void)0,
      {
        const FormaTableView view = forma_table_view_get(handle, type);
        real64               sum  = 0.0;

        for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
          sum += ((const Particle *)forma_table_view_record_get(view, order[i]))->energy;
        }

        f_benchmark_sink = sum;
      },
      (void)0);
  F_BENCHMARK_TIME(
      "read at random", "Forma, record by record", (void)0,
      {
        real64 sum = 0.0;

        for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
          sum += ((const Particle *)forma_table_record_get(handle, type, order[i]))->energy;
        }

        f_benchmark_sink = sum;
      },
      (void)0);

  size  = forma_handle_image_size_get(handle);
  image = (byte *)nexus_memory_allocate(size);
  out   = (Particle *)nexus_memory_allocate((uint_large)F_BENCHMARK_RECORDS * NEXUS_SIZEOF(Particle));

  F_BENCHMARK_TIME("to a memory buffer", "Forma", (void)0, forma_handle_image_write(handle, image), (void)0);
  F_BENCHMARK_TIME("from a memory buffer", "Forma, full check", (void)0,
                   f_benchmark_check(forma_handle_open_image(runtime, image, size, NULL, &other)), forma_handle_destroy(other));
  {
    const FormaOpenDescriptor structure = {FOM_READ, FVL_STRUCTURE, FALSE};

    F_BENCHMARK_TIME("from a memory buffer", "Forma, structure only", (void)0,
                     f_benchmark_check(forma_handle_open_image(runtime, image, size, &structure, &other)), forma_handle_destroy(other));
  }
  F_BENCHMARK_TIME("copy out to structs", "Forma", (void)0, f_benchmark_check(forma_table_records_copy(handle, type, 0U, F_BENCHMARK_RECORDS, out)),
                   (void)0);
  F_BENCHMARK_TIME("save to a new file, durable", "Forma", (void)0, f_benchmark_check(forma_handle_save_as(handle, path.buffer)), (void)0);
  forma_handle_destroy(handle);

  {
    const FormaOpenDescriptor write = {FOM_WRITE, FVL_STRUCTURE, FALSE};

    f_benchmark_check(forma_handle_open(runtime, path.buffer, &write, &handle));
    F_BENCHMARK_TIME("change one record, durable", "Forma, commit", ((Particle *)forma_table_record_edit(handle, type, 0U))->energy += 1.0,
                     f_benchmark_check(forma_handle_commit(handle)), (void)0);
    F_BENCHMARK_TIME(
        "change 1% of records, durable", "Forma, commit",
        {
          for (i = 0U; i < F_BENCHMARK_RECORDS; i += 100U) {
            ((Particle *)forma_table_record_edit(handle, type, i))->energy += 1.0;
          }
        },
        f_benchmark_check(forma_handle_commit(handle)), (void)0);
    forma_handle_destroy(handle);
  }

  f_benchmark_open(runtime, "open a file", "Forma, full check", path.buffer, FVL_FULL, 0U);
  f_benchmark_open(runtime, "open a file", "Forma, structure only", path.buffer, FVL_STRUCTURE, 0U);
  f_benchmark_open(runtime, "open a file and read all", "Forma, full check", path.buffer, FVL_FULL, type);
  f_benchmark_open(runtime, "open a file and read all", "Forma, structure only", path.buffer, FVL_STRUCTURE, type);

  /* The same file read by a program whose type has gained a field. */
  changed = forma_runtime_create(echo, NULL);
  f_benchmark_check(forma_parser_declarations_register(changed,
                                                       "struct Particle { uint32_t identifier; float position[3]; float velocity[3]; "
                                                       "uint8_t alive; double energy; float mass FORMA_DEFAULT(1); };",
                                                       NULL));
  NEXUS_PROGRAM_ASSERT_ALWAYS(forma_runtime_type_definition_id_find(changed, "Particle", &later), "Particle is registered");
  {
    const FormaOpenDescriptor read  = {FOM_READ, FVL_FULL, FALSE};
    FormaHandle              *older = NULL;

    /* A table converts when first used, so the first record is read too. */
    F_BENCHMARK_TIME(
        "open a file of an older type", "Forma", (void)0,
        {
          f_benchmark_check(forma_handle_open(changed, path.buffer, &read, &older));
          NEXUS_PROGRAM_ASSERT_ALWAYS(forma_table_record_get(older, later, 0U) != NULL, "the records convert");
        },
        forma_handle_destroy(older));
  }
  forma_runtime_destroy(changed);

  if (F_BENCHMARK_RECORDS == 1000000U) {
    handle = f_benchmark_document_build(runtime, type, source);
    F_BENCHMARK_TIME("write as text", "Forma", text = nexus_strings_string_builder_create_growable(1U << 20U),
                     f_benchmark_check(forma_format_write(handle, &text)), nexus_strings_string_builder_destroy(&text));
    text = nexus_strings_string_builder_create_growable(1U << 20U);
    f_benchmark_check(forma_format_write(handle, &text));
    F_BENCHMARK_TIME("read from text", "Forma", (void)0,
                     f_benchmark_check(forma_format_read(runtime, nexus_strings_string_builder_string_get(&text), &other)),
                     forma_handle_destroy(other));
    (void)nexus_stdio_stdout_write_formatted("sizes: image %lu bytes, text %lu bytes, structs %lu bytes\n", (unsigned long)size,
                                             (unsigned long)nexus_strings_string_builder_length_get(&text),
                                             (unsigned long)F_BENCHMARK_RECORDS * NEXUS_SIZEOF(Particle));
    nexus_strings_string_builder_destroy(&text);
    forma_handle_destroy(handle);
  }

  f_benchmark_check(nexus_filesystem_file_delete(&path));
  path = nexus_filesystem_path_create("f_benchmark.forma.journal");
  f_benchmark_check(nexus_filesystem_file_delete(&path));
  nexus_memory_deallocate(out);
  nexus_memory_deallocate(image);
  forma_runtime_destroy(runtime);
}

int main(void) {
  Particle          *source = (Particle *)nexus_memory_allocate((uint_large)F_BENCHMARK_RECORDS * NEXUS_SIZEOF(Particle));
  uint32            *order  = (uint32 *)nexus_memory_allocate((uint_large)F_BENCHMARK_RECORDS * NEXUS_SIZEOF(uint32));
  unsigned long long state  = F_BENCHMARK_SEED;
  EchoRuntime       *echo   = NULL;
  uint32             i;

  nexus_memory_bytes_clear(source, (uint_large)F_BENCHMARK_RECORDS * NEXUS_SIZEOF(Particle));

  for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
    F_BENCHMARK_FILL(source[i], i);
    F_BENCHMARK_NEXT(state);
    order[i] = F_BENCHMARK_INDEX(state);
  }

  f_benchmark_check(echo_runtime_create(NULL, &echo));
  f_benchmark_raw(source, order);
  f_benchmark_forma(echo, source, order);
  f_benchmark_check(echo_runtime_close(echo));
  echo_runtime_destroy(echo);

  nexus_memory_deallocate(order);
  nexus_memory_deallocate(source);

  return 0;
}
