#pragma once

#include <cstdio>
#include <cstdlib>

// Operations that drive a fixture must run even when built outside CTest with NDEBUG.
#define CHECK_FIXTURE(expression) do { \
  if (!(expression)) { \
    std::fprintf(stderr, "%s:%d: fixture failed: %s\n", __FILE__, __LINE__, #expression); \
    std::abort(); \
  } \
} while (false)
