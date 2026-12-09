/* tiny_test.h - minimal host test runner (plain C, no framework). One binary per test file;
 * ctest treats a non-zero exit code as failure. */
#ifndef TINY_TEST_H
#define TINY_TEST_H
#include <stdio.h>
#include <string.h>

static int tt_fails = 0, tt_passes = 0, tt_verbose = 0;

#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); tt_fails++; } \
                           else { tt_passes++; if (tt_verbose) printf("ok:   %s\n", msg); } } while (0)

#define TT_BEGIN(argc, argv) do { tt_verbose = ((argc) > 1 && strcmp((argv)[1], "-v") == 0); } while (0)
#define TT_END(name) do { printf("%s: %d checks passed, %d failed -> %s\n", name, tt_passes, tt_fails, \
                                 tt_fails ? "TEST FAILED" : "ALL TESTS PASSED"); \
                          return tt_fails ? 1 : 0; } while (0)
#endif
