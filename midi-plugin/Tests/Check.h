#pragma once
#include <stdio.h>

static int gChecks = 0, gFailures = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        gChecks++;                                                                                 \
        if (!(cond)) {                                                                             \
            gFailures++;                                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

static int Report(const char *name) {
    printf("%s: %d checks, %d failures\n", name, gChecks, gFailures);
    return gFailures != 0;
}
