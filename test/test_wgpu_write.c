/* Exercise the renderer's upload loop with a recording queue, no adapter needed. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef int WGPUQueue;
typedef int WGPUBuffer;
static uint8_t data[30350496];
static uint64_t start;
static size_t used, calls, total;
static void wgpuQueueWriteBuffer(WGPUQueue q, WGPUBuffer b, uint64_t offset, const void *src, size_t n) {
  if (q != 7 || b != 9 || offset != start + used || src != data + used ||
      !n || n > 4194304 || (n & 3) || n > total - used) {
    fprintf(stderr, "invalid write of %zu bytes at byte %zu of %zu\n", n, used, total);
    exit(1);
  }
  used += n;
  calls++;
}
#include "gen_wgpu_write.h"

int main(void) {
  const size_t sizes[] = { 0, 4, 4194300, 4194304, 4194308, 5129036, 8388608, sizeof data };
  for (size_t i = 0; i < sizeof sizes / sizeof *sizes; i++) {
    start = i % 2 ? 17108300 : (UINT64_C(1) << 32) + 12;
    total = sizes[i];
    calls = used = 0;
    t3_write_buffer(7, 9, start, data, total);
    if (used != total || calls != (total + 4194303) / 4194304) return 1;
  }
  return 0;
}
