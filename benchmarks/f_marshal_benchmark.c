/*
Marshal on the workload f_benchmark.c runs for Forma and for plain structs. It is its own program,
in plain C, because Marshal's headers and Nexus's name the same types differently. Marshal is not
part of the workspace; see FORMA_MARSHAL_DIRECTORY in CMakeLists.txt.
*/

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "marshal.h"

#include "./f_benchmark.h"

#define STORE "Marshal"

/* Byte offsets in Marshal's packed record. */
#define RECORD_SIZE     37U
#define RECORD_POSITION 4U
#define RECORD_VELOCITY 16U
#define RECORD_ALIVE    28U
#define RECORD_ENERGY   29U

typedef struct Particle {
  uint32_t identifier;
  float    position[3];
  float    velocity[3];
  uint8_t  alive;
  double   energy;
} Particle;

static volatile double f_marshal_sink;

#define TIME_AS(operation, store, rounds, setup, work, teardown)                                                                                     \
  do {                                                                                                                                               \
    double best = 1.0e30;                                                                                                                            \
    int    round;                                                                                                                                    \
                                                                                                                                                     \
    for (round = 0; round < (rounds); round++) {                                                                                                     \
      double start;                                                                                                                                  \
      double elapsed;                                                                                                                                \
                                                                                                                                                     \
      setup;                                                                                                                                         \
      start = f_marshal_now();                                                                                                                       \
      work;                                                                                                                                          \
      elapsed = f_marshal_now() - start;                                                                                                             \
      teardown;                                                                                                                                      \
      best = elapsed < best ? elapsed : best;                                                                                                        \
    }                                                                                                                                                \
                                                                                                                                                     \
    (void)printf(F_BENCHMARK_LINE, (operation), (store), best);                                                                                      \
    (void)fflush(stdout);                                                                                                                            \
  } while (0)

#define TIME(operation, rounds, setup, work, teardown) TIME_AS(operation, STORE, rounds, setup, work, teardown)

static double f_marshal_now(void) {
  struct timespec now;

  (void)clock_gettime(CLOCK_MONOTONIC, &now); // NOLINT(misc-include-cleaner)

  return ((double)now.tv_sec * 1000.0) + ((double)now.tv_nsec / 1.0e6);
}

static void f_marshal_check(int ok, const char *what) {
  if (!ok) {
    (void)fprintf(stderr, "Marshal benchmark: %s failed\n", what);
    exit(1);
  }
}

static void *f_marshal_map(size_t size) {
  void *memory = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

  f_marshal_check(memory != MAP_FAILED, "mmap");

  return memory;
}

static MarshalHandleHeader *f_marshal_create(MarshalTypeID *out_type, MarshalAllocationID *out_allocation, uint8 **out_data) {
  MarshalStructMember  members[5];
  MarshalHandleHeader *handle = marshal_handle_create_empty(((size_t)F_BENCHMARK_RECORDS * RECORD_SIZE) + 4096U);
  static const struct {
    const char *name;
    int         type;
    int         vector;
  } fields[5] = {{"identifier", MARSHAL_TYPE_UINT32, 1},
                 {"position", MARSHAL_TYPE_REAL32, 3},
                 {"velocity", MARSHAL_TYPE_REAL32, 3},
                 {"alive", MARSHAL_TYPE_UINT8, 1},
                 {"energy", MARSHAL_TYPE_REAL64, 1}};
  int i;

  memset(members, 0, sizeof(members));

  for (i = 0; i < 5; i++) {
    members[i].type    = (MarshalTypeID)fields[i].type;
    members[i].vector  = (uint32)fields[i].vector;
    members[i].name    = (char *)fields[i].name;
    members[i].comment = (char *)"";
  }

  *out_type = marshal_struct_allocate(handle, (char *)"Particle", (char *)"", 0, 5, members);
  f_marshal_check(marshal_type_sizeof(handle, *out_type) == RECORD_SIZE, "packed record size");
  *out_data = marshal_allocation_allocate(handle, F_BENCHMARK_RECORDS, *out_type, out_allocation, NULL, 0, FALSE);
  f_marshal_check(*out_data != NULL, "allocation");
  /* No named root: in a handle without a root struct, naming one adds a pointer member to Particle. The ID finds the records. */

  return handle;
}

static void f_marshal_fill(uint8 *data, const Particle *source) {
  unsigned i;

  for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
    uint8 *record = data + ((size_t)i * RECORD_SIZE);

    memcpy(record, &source[i].identifier, 4U);
    memcpy(record + RECORD_POSITION, source[i].position, 12U);
    memcpy(record + RECORD_VELOCITY, source[i].velocity, 12U);
    record[RECORD_ALIVE] = source[i].alive;
    memcpy(record + RECORD_ENERGY, &source[i].energy, 8U);
  }
}

static void f_marshal_copy_out(const uint8 *data, Particle *target) {
  unsigned i;

  for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
    const uint8 *record = data + ((size_t)i * RECORD_SIZE);

    memcpy(&target[i].identifier, record, 4U);
    memcpy(target[i].position, record + RECORD_POSITION, 12U);
    memcpy(target[i].velocity, record + RECORD_VELOCITY, 12U);
    target[i].alive = record[RECORD_ALIVE];
    memcpy(&target[i].energy, record + RECORD_ENERGY, 8U);
  }
}

static uint8 *f_marshal_particles(MarshalHandleHeader *handle, MarshalAllocationID allocation) {
  size_t        length = 0;
  MarshalTypeID type;
  uint8        *data = marshal_allocation_get(handle, allocation, &length, &type, NULL, NULL);

  f_marshal_check(data != NULL && marshal_type_sizeof(handle, type) == RECORD_SIZE, "record lookup");

  return data;
}

/* Every record read back through Marshal's own lookup must be the one written, or the timings measure something else. */
static void f_marshal_verify_records(const uint8 *data, const Particle *source) {
  unsigned i;

  for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
    const uint8 *record = data + ((size_t)i * RECORD_SIZE);

    f_marshal_check(memcmp(record, &source[i].identifier, 4U) == 0 && memcmp(record + RECORD_POSITION, source[i].position, 12U) == 0 &&
                        memcmp(record + RECORD_VELOCITY, source[i].velocity, 12U) == 0 && record[RECORD_ALIVE] == source[i].alive &&
                        memcmp(record + RECORD_ENERGY, &source[i].energy, 8U) == 0,
                    "record content");
  }
}

static double f_marshal_sum(const uint8 *data) {
  double   sum = 0.0;
  unsigned i;

  for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
    const uint8 *record = data + ((size_t)i * RECORD_SIZE);
    double       energy;
    float        first;

    memcpy(&energy, record + RECORD_ENERGY, 8U);
    memcpy(&first, record + RECORD_POSITION, 4U);
    sum += energy + (double)first;
  }

  return sum;
}

static void f_marshal_move(uint8 *data) {
  unsigned i;

  for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
    uint8 *record = data + ((size_t)i * RECORD_SIZE);
    float  position[3];
    float  velocity[3];

    memcpy(position, record + RECORD_POSITION, 12U);
    memcpy(velocity, record + RECORD_VELOCITY, 12U);
    position[0] += velocity[0] * F_BENCHMARK_STEP;
    position[1] += velocity[1] * F_BENCHMARK_STEP;
    position[2] += velocity[2] * F_BENCHMARK_STEP;
    memcpy(record + RECORD_POSITION, position, 12U);
  }
}

/* The same durable replacement the raw and Forma rows end in. */
static void f_marshal_save(MarshalHandleHeader *handle, const char *temporary, const char *path) {
  FILE *file = fopen(temporary, "wb");
  int   directory;

  f_marshal_check(file != NULL, "open for writing");
  f_marshal_check(marshal_handle_write_to_handle(handle, file) != 0, "write");
  f_marshal_check(fflush(file) == 0 && fdatasync(fileno(file)) == 0 && fclose(file) == 0, "sync");
  f_marshal_check(rename(temporary, path) == 0, "rename");
  directory = open(".", O_RDONLY | O_DIRECTORY);
  f_marshal_check(directory >= 0 && fsync(directory) == 0 && close(directory) == 0, "directory sync");
}

/* A file mapped and used where it lies, with no copy: marshal_handle_create_static. */
typedef struct MarshalMapping {
  MarshalHandleHeader handle;
  uint8              *bytes;
  size_t              size;
} MarshalMapping;

static void f_marshal_mapping_open(MarshalMapping *mapping, const char *path, int sharing, MarshalVerificationLevel level) {
  struct stat status;
  int         file = open(path, sharing == MAP_SHARED ? O_RDWR : O_RDONLY);

  f_marshal_check(file >= 0 && fstat(file, &status) == 0, "open to map");
  mapping->size  = (size_t)status.st_size;
  mapping->bytes = (uint8 *)mmap(NULL, mapping->size, PROT_READ | PROT_WRITE, sharing, file, 0);
  f_marshal_check(mapping->bytes != MAP_FAILED && close(file) == 0, "map");
  f_marshal_check(marshal_handle_create_static(&mapping->handle, mapping->bytes, mapping->size, level) != NULL, "handle on a mapping");
}

static void f_marshal_mapping_close(MarshalMapping *mapping) {
  marshal_handle_free(&mapping->handle);
  f_marshal_check(munmap(mapping->bytes, mapping->size) == 0, "unmap");
}

static void f_marshal_run_mapped(const char *path, MarshalAllocationID allocation, double expected_sum) {
  MarshalMapping mapping;
  uint8         *data;
  uint32         i;

#define STORE_MAPPED(store, level)                                                                                                                   \
  TIME_AS("open a file", (store), F_BENCHMARK_ROUNDS, (void)0, f_marshal_mapping_open(&mapping, path, MAP_PRIVATE, (level)),                         \
          f_marshal_mapping_close(&mapping));                                                                                                        \
  TIME_AS(                                                                                                                                           \
      "open a file and read all", (store), F_BENCHMARK_ROUNDS, (void)0,                                                                              \
      {                                                                                                                                              \
        f_marshal_mapping_open(&mapping, path, MAP_PRIVATE, (level));                                                                                \
        f_marshal_sink = f_marshal_sum(f_marshal_particles(&mapping.handle, allocation));                                                            \
      },                                                                                                                                             \
      {                                                                                                                                              \
        f_marshal_check(f_marshal_sink == expected_sum, "mapped content");                                                                           \
        f_marshal_mapping_close(&mapping);                                                                                                           \
      })

  STORE_MAPPED("Marshal, mapped", MARSHAL_VL_VERIFY_SILENT);
  STORE_MAPPED("Marshal, mapped as is", MARSHAL_VL_NONE);

  f_marshal_mapping_open(&mapping, path, MAP_SHARED, MARSHAL_VL_VERIFY_SILENT);
  data = f_marshal_particles(&mapping.handle, allocation);

  /* In place and durable, but not atomic: a crash may leave a record half written. */
  TIME_AS(
      "change one record, durable", "Marshal, mapped", F_BENCHMARK_ROUNDS, data[RECORD_ENERGY]++,
      {
        uint8 *page = data - ((size_t)(data - mapping.bytes) % 4096U);

        f_marshal_check(msync(page, 8192U, MS_SYNC) == 0, "page sync");
      },
      (void)0);
  TIME_AS(
      "change 1% of records, durable", "Marshal, mapped", F_BENCHMARK_ROUNDS,
      {
        for (i = 0U; i < F_BENCHMARK_RECORDS; i += 100U) {
          data[((size_t)i * RECORD_SIZE) + RECORD_ENERGY]++;
        }
      },
      f_marshal_check(msync(mapping.bytes, mapping.size, MS_SYNC) == 0, "file sync"), (void)0);
  f_marshal_mapping_close(&mapping);
}

static void f_marshal_run(const Particle *source, const unsigned *order) {
  Particle            *target = (Particle *)f_marshal_map((size_t)F_BENCHMARK_RECORDS * sizeof(Particle));
  MarshalHandleHeader *handle = NULL;
  MarshalHandleHeader *read   = NULL;
  MarshalTypeID        type;
  MarshalAllocationID  allocation;
  uint8               *data = NULL;
  uint8               *buffer;
  size_t               buffer_size;
  unsigned             i;

  TIME(
      "build from structs", F_BENCHMARK_ROUNDS, (void)0,
      {
        handle = f_marshal_create(&type, &allocation, &data);
        f_marshal_fill(data, source);
      },
      marshal_handle_free(handle));

  handle = f_marshal_create(&type, &allocation, &data);
  f_marshal_fill(data, source);
  f_marshal_verify_records(f_marshal_particles(handle, allocation), source);

  TIME("read all, two fields", F_BENCHMARK_ROUNDS, (void)0, f_marshal_sink = f_marshal_sum(data), (void)0);
  TIME("update all, three fields", F_BENCHMARK_ROUNDS, (void)0, f_marshal_move(data), (void)0);
  TIME(
      "read at random", F_BENCHMARK_ROUNDS, (void)0,
      {
        double sum = 0.0;

        for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
          double energy;

          memcpy(&energy, data + ((size_t)order[i] * RECORD_SIZE) + RECORD_ENERGY, 8U);
          sum += energy;
        }

        f_marshal_sink = sum;
      },
      (void)0);

  buffer_size = marshal_handle_write_buffer_size(handle);
  buffer      = (uint8 *)f_marshal_map(buffer_size);

  TIME("to a memory buffer", F_BENCHMARK_ROUNDS, (void)0, marshal_handle_write_buffer(handle, buffer), (void)0);
  TIME("from a memory buffer", F_BENCHMARK_ROUNDS, (void)0, read = marshal_handle_read_buffer(buffer, buffer_size, 0, MARSHAL_VL_VERIFY_SILENT), {
    f_marshal_check(read != NULL, "read from buffer");
    marshal_handle_free(read);
  });
  TIME("copy out to structs", F_BENCHMARK_ROUNDS, (void)0, f_marshal_copy_out(data, target), (void)0);
  TIME("save to a new file, durable", F_BENCHMARK_ROUNDS, (void)0, f_marshal_save(handle, "f_marshal.tmp", "f_marshal.bin"), (void)0);
  TIME("change one record, durable", F_BENCHMARK_ROUNDS, data[RECORD_ENERGY]++, f_marshal_save(handle, "f_marshal.tmp", "f_marshal.bin"), (void)0);
  TIME(
      "open a file and read all", F_BENCHMARK_ROUNDS, (void)0,
      {
        read = marshal_handle_read_file((char *)"f_marshal.bin", 0, MARSHAL_VL_VERIFY_SILENT);
        f_marshal_check(read != NULL, "read file");
        f_marshal_sink = f_marshal_sum(f_marshal_particles(read, allocation));
      },
      marshal_handle_free(read));

  TIME_AS(
      "from a memory buffer", "Marshal, in place", F_BENCHMARK_ROUNDS, (void)0,
      {
        MarshalHandleHeader stack_handle;

        f_marshal_check(marshal_handle_create_static(&stack_handle, buffer, buffer_size, MARSHAL_VL_VERIFY_SILENT) != NULL, "handle on a buffer");
      },
      (void)0);

  /* The saved file holds what the records in memory hold now. */
  f_marshal_save(handle, "f_marshal.tmp", "f_marshal.bin");

  /* The counterpart of opening a file of an older type: a member with a default is added to every record. */
  TIME(
      "open a file of an older type", F_BENCHMARK_ROUNDS, (void)0,
      {
        MarshalStructMember added;
        float               one = 1.0f;

        memset(&added, 0, sizeof(added));
        added.type        = MARSHAL_TYPE_REAL32;
        added.vector      = 1;
        added.name        = (char *)"mass";
        added.comment     = (char *)"";
        added.has_default = TRUE;
        memcpy(&added.default_value, &one, sizeof(one));

        read = marshal_handle_read_file((char *)"f_marshal.bin", 0, MARSHAL_VL_VERIFY_SILENT);
        f_marshal_check(read != NULL, "read file");
        f_marshal_check(marshal_struct_member_adds(read, type, &added) != 0, "member add");
      },
      marshal_handle_free(read));

  f_marshal_run_mapped("f_marshal.bin", allocation, f_marshal_sum(data));

  if (F_BENCHMARK_RECORDS == 1000000U) {
    char  *text   = NULL;
    size_t length = 0;

    TIME(
        "write as text", 1, (void)0,
        {
          FILE *stream = open_memstream(&text, &length);

          f_marshal_check(stream != NULL, "text stream");
          marshal_print(handle, stream, FALSE);
          (void)fclose(stream);
        },
        (void)0);
    (void)printf("sizes: image %lu bytes, text %lu bytes\n", (unsigned long)buffer_size, (unsigned long)length);
    free(text);
  }

  (void)unlink("f_marshal.bin");
  (void)munmap(buffer, buffer_size);
  (void)munmap(target, (size_t)F_BENCHMARK_RECORDS * sizeof(Particle));
  marshal_handle_free(handle);
}

int main(void) {
  Particle          *source = (Particle *)calloc(F_BENCHMARK_RECORDS, sizeof(Particle));
  unsigned          *order  = (unsigned *)malloc((size_t)F_BENCHMARK_RECORDS * sizeof(unsigned));
  unsigned long long state  = F_BENCHMARK_SEED;
  unsigned           i;

  f_marshal_check(source != NULL && order != NULL, "allocation");

  for (i = 0U; i < F_BENCHMARK_RECORDS; i++) {
    F_BENCHMARK_FILL(source[i], i);
    F_BENCHMARK_NEXT(state);
    order[i] = F_BENCHMARK_INDEX(state);
  }

  f_marshal_run(source, order);
  free(order);
  free(source);

  return 0;
}
