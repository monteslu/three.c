/* WebGPU: a mipmapped texture's levels under 8 texels on a side are drawn through a scratch target and copied into
 * place (gen_wgpu.c generate_mipmaps_layers): no mip pass draws into a target smaller than 8 on a side, and the chain
 * holds the bytes drawing each level in place gives. Mesa's lavapipe drawing into such a level corrupts memory now and
 * then (a lit scene's every pixel +Inf from then on, about one run in a hundred on CI runners).
 * Textures: a 37 x 20 DataTexture (odd and not square: levels 18 x 10, 9 x 5, 4 x 2, 2 x 1, 1 x 1) and a 64 x 64 one,
 * sRGB, each drawn as a quad's map so three.c uploads it and makes its chain; every level is read back.
 *   ./test_wgpu_mip_small            prints each texture's levels as hex (one line a level) and checks the smallest
 *                                    target a mip pass drew into: at least 8 (exit 1 otherwise)
 * test/run.sh runs it as it is and with T3_TEST_MIP_DIRECT=1 (every level drawn in place, as before: the control, whose
 * smallest target is 1 and must fail the check), and compares the two runs' levels: the same bytes.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"
#include "gen_wgpu.h"

static int errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (errors++ < 4) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static void map_cb(WGPUMapAsyncStatus st, WGPUStringView m, void *u1, void *u2) { (void)m; (void)u2; *(int *)u1 = st == WGPUMapAsyncStatus_Success ? 1 : -1; }

/* every level of tex (RGBA8, width w, height h) printed as hex, one line a level */
static bool dump_levels(WGPUInstance inst, WGPUDevice dev, WGPUQueue q, WGPUTexture tex, const char *name) {
  uint32_t w = wgpuTextureGetWidth(tex), h = wgpuTextureGetHeight(tex), levels = wgpuTextureGetMipLevelCount(tex);
  for (uint32_t lv = 0; lv < levels; lv++) {
    uint32_t lw = w >> lv ? w >> lv : 1, lh = h >> lv ? h >> lv : 1, row = (lw * 4 + 255) & ~255u;
    WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = (uint64_t)row * lh };
    WGPUBuffer buf = wgpuDeviceCreateBuffer(dev, &bd);
    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(dev, NULL);
    WGPUTexelCopyTextureInfo src = { .texture = tex, .mipLevel = lv, .aspect = WGPUTextureAspect_All };
    WGPUTexelCopyBufferInfo dst = { .buffer = buf, .layout = { .bytesPerRow = row, .rowsPerImage = lh } };
    wgpuCommandEncoderCopyTextureToBuffer(enc, &src, &dst, &(WGPUExtent3D){ lw, lh, 1 });
    WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
    wgpuQueueSubmit(q, 1, &cb);
    wgpuCommandBufferRelease(cb);
    wgpuCommandEncoderRelease(enc);
    int done = 0;
    wgpuBufferMapAsync(buf, WGPUMapMode_Read, 0, bd.size, (WGPUBufferMapCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = map_cb, .userdata1 = &done });
    while (!done) wgpuInstanceProcessEvents(inst);
    if (done < 0) { fprintf(stderr, "%s level %u: the read back failed\n", name, lv); return false; }
    const uint8_t *p = wgpuBufferGetConstMappedRange(buf, 0, bd.size);
    printf("%s level %u (%u x %u): ", name, lv, lw, lh);
    for (uint32_t y = 0; y < lh; y++) for (uint32_t x = 0; x < lw * 4; x++) printf("%02x", p[(size_t)y * row + x]);
    putchar('\n');
    wgpuBufferUnmap(buf);
    wgpuBufferRelease(buf);
  }
  return true;
}

static t3_texture *pattern(int w, int h, uint32_t seed) {
  uint8_t *px = malloc((size_t)w * h * 4);
  for (int i = 0; i < w * h * 4; i++) { seed = seed * 1664525u + 1013904223u; px[i] = (uint8_t)(seed >> 24); }
  t3_texture *t = t3_data_texture_new(w, h, px);
  free(px);
  t->color_space = T3_SRGB_COLOR_SPACE;
  t->generate_mipmaps = true;
  t->min_filter = T3_LINEAR_MIPMAP_LINEAR;
  t->version++;
  return t;
}

int main(void) {
  WGPUInstance inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL;
  int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Compatibility };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) { puts("no WebGPU adapter"); return 77; }
  WGPUDevice dev = NULL;
  done = 0;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) { puts("no WebGPU device"); return 77; }
  WGPUQueue queue = wgpuDeviceGetQueue(dev);
  t3_renderer *r = t3_renderer_new(16, 16);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);

  t3_texture *tex[2] = { pattern(37, 20, 7), pattern(64, 64, 11) };
  const char *names[2] = { "37x20", "64x64" };
  t3_scene *s = t3_scene_new();
  t3_geometry *g = t3_plane_geometry_new(2, 2, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_mesh *quad = t3_mesh_new(g, m);
  t3_object_add(&s->base, quad);
  t3_camera *cam = t3_orthographic_camera_new(-1, 1, 1, -1, 0.1f, 10);
  t3_object_set_position(cam, 0, 0, 5);
  int fails = 0;
  for (int i = 0; i < 2; i++) {
    t3_material_set_map(m, tex[i]);
    t3_renderer_render(r, s, cam);
    t3_renderer_wgpu_submit(r);
    WGPUTexture h = t3_wgpu_texture_handle(tex[i]);
    if (!h || wgpuTextureGetMipLevelCount(h) < 2) { printf("FAIL  %s: no mipmapped texture made\n", names[i]); fails++; continue; }
    if (!dump_levels(inst, dev, queue, h, names[i])) fails++;
  }
  int side = t3_wgpu_mip_min_target();
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  if (side < 8) { printf("FAIL  a mip pass drew into a target %d texel(s) on a side (at least 8 wanted)\n", side); fails++; }
  else printf("ok    the smallest target a mip pass drew into: %d texels on a side\n", side);
  t3_material_set_map(m, NULL);
  t3_release(quad); t3_release(g); t3_release(m); t3_release(s); t3_release(cam);
  t3_release(tex[0]); t3_release(tex[1]);
  t3_renderer_destroy(r);
  wgpuQueueRelease(queue);
  wgpuDeviceRelease(dev);
  wgpuAdapterRelease(ad);
  wgpuInstanceRelease(inst);
  return fails ? 1 : 0;
}
