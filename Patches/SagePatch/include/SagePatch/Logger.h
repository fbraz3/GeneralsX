#pragma once

#include <stdio.h>

// GeneralsX @bugfix MrMeeseeks 28/12/2026 Flush stderr after SagePatch diagnostics so release logs appear immediately
#define SAGEPATCH_LOG(fmt, ...) \
    do { \
        fprintf(stderr, "[sagepatch] " fmt "\n", ##__VA_ARGS__); \
        fflush(stderr); \
    } while (0)
