#ifndef T3_GEN_WGPU_WRITE_H
#define T3_GEN_WGPU_WRITE_H

/* A large upload can abort in Dawn's staging path (observed switching
 * scenes on Vulkan). Bound each write as Cartwheel's 2D renderer does.
 * The caller supplies an aligned offset and a padded, four-byte multiple.
 * Queue order preserves the complete range before any subsequent draw. */
static inline void t3_write_buffer(WGPUQueue queue, WGPUBuffer buffer, uint64_t offset, const void *data, size_t size) {
  const size_t chunk = (size_t)4 << 20;
  const uint8_t *src = data;
  while (size > chunk) {
    wgpuQueueWriteBuffer(queue, buffer, offset, src, chunk);
    offset += chunk;
    src += chunk;
    size -= chunk;
  }
  if (size) wgpuQueueWriteBuffer(queue, buffer, offset, src, size);
}
#endif
