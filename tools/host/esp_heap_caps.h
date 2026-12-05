// Host-build stub. Heap caps degrade to plain malloc.
#pragma once
#include <cstdlib>
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0
#define MALLOC_CAP_DMA 0
inline void* heap_caps_malloc(size_t n, int) { return malloc(n); }
inline void* heap_caps_aligned_alloc(size_t align, size_t n, int) {
  void* p = nullptr;
  if (posix_memalign(&p, align, n) != 0) return nullptr;
  return p;
}
// Heap introspection (the firmware's /mem command) has nothing to report here.
inline size_t heap_caps_get_free_size(int) { return 0; }
inline size_t heap_caps_get_largest_free_block(int) { return 0; }
inline size_t heap_caps_get_minimum_free_size(int) { return 0; }
