#pragma once

/*
The workload both benchmark programs run, in plain C so that Marshal's headers and Nexus's,
which name the same types differently, never meet.
*/

/* Define it when compiling to measure another size. */
#ifndef F_BENCHMARK_RECORDS
#  define F_BENCHMARK_RECORDS 1000000U
#endif
#define F_BENCHMARK_ROUNDS 5
#define F_BENCHMARK_STEP   0.016f
#define F_BENCHMARK_SEED   0x5EED0F0A2D15C0DEULL

/* Record i of the workload, in every store. */
#define F_BENCHMARK_FILL(record, i)                                                                                                                  \
  do {                                                                                                                                               \
    (record).identifier  = (i);                                                                                                                      \
    (record).position[0] = (float)(i) * 0.5f;                                                                                                        \
    (record).position[1] = (float)(i) * 0.25f;                                                                                                       \
    (record).position[2] = 1.0f;                                                                                                                     \
    (record).velocity[0] = 1.0f;                                                                                                                     \
    (record).velocity[1] = 0.5f;                                                                                                                     \
    (record).velocity[2] = (float)((i) % 7U);                                                                                                        \
    (record).alive       = (unsigned char)((i) % 3U != 0U);                                                                                          \
    (record).energy      = (double)(i) * 0.001;                                                                                                      \
  } while (0)

/* The order of record visits for random access: the same in both programs. */
#define F_BENCHMARK_NEXT(state)  ((state) = ((state) * 6364136223846793005ULL) + 1442695040888963407ULL)
#define F_BENCHMARK_INDEX(state) ((unsigned)(((state) >> 33) % F_BENCHMARK_RECORDS))

/* One result line: what was timed, for which store, and the best of the rounds. */
#define F_BENCHMARK_LINE "%-34s %-22s %12.5f ms\n"
