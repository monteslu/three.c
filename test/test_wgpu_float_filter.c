/* WebGPU: 32-bit float textures read by a program that declares its map filterable (MeshBasicMaterial.map, linear
 * filters), as r187 binds them (WebGPUBindingUtils): on a device with float32-filterable a FloatType texture is a
 * filterable "float" binding and the picture is filtered; on a device without it, an "unfilterable-float" binding
 * with a non-filtering sampler, so the texels are read nearest. Two textures, each two texels wide (black, white)
 * stretched over the whole picture: a DataTexture of FloatType, and a render target of FloatType drawn here (its
 * right texel white) and read as a map.
 *   ./test_wgpu_float_filter --feature      the device asks for float32-filterable (77 when the adapter lacks it):
 *                                           both pictures a gradient
 *   ./test_wgpu_float_filter --no-feature   the device has no such feature: both pictures two flat halves
 * Each leg: no WebGPU error, and the quad drawn. The control (T3_TEST_WGPU_F32_OLD=1 with --no-feature) binds the
 * textures as the program declares them, the bind before this rule: validation errors, the quads lost, and must fail.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter (or feature) is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 64
#define H 16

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

/* the middle row's distinct red values, and how many pixels are the clear colour (blue) */
static void survey(const uint8_t *px, int *levels, int *clear) {
  bool seen[256] = { false };
  *levels = 0; *clear = 0;
  for (int x = 0; x < W; x++) {
    const uint8_t *p = px + ((H / 2) * W + x) * 4;
    if (p[2] > 200 && p[0] < 40) { (*clear)++; continue; }
    if (!seen[p[0]]) { seen[p[0]] = true; (*levels)++; }
  }
}

int main(int argc, char **argv) {
  if (argc < 2 || (strcmp(argv[1], "--feature") && strcmp(argv[1], "--no-feature"))) {
    fprintf(stderr, "usage: test_wgpu_float_filter --feature|--no-feature\n");
    return 2;
  }
  bool feature = !strcmp(argv[1], "--feature");
  WGPUInstance inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL;
  int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Compatibility };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) { puts("no WebGPU adapter"); return 77; }
  if (feature && !wgpuAdapterHasFeature(ad, WGPUFeatureName_Float32Filterable)) { puts("the adapter has no float32-filterable"); return 77; }
  WGPUDevice dev = NULL;
  done = 0;
  WGPUFeatureName want = WGPUFeatureName_Float32Filterable;
  WGPUDeviceDescriptor dd = { .requiredFeatureCount = feature ? 1 : 0, .requiredFeatures = &want, .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) { puts("no WebGPU device"); return 77; }
  if (wgpuDeviceHasFeature(dev, WGPUFeatureName_Float32Filterable) != (WGPUBool)feature) {
    printf("FAIL  the device %s float32-filterable\n", feature ? "lacks" : "has");
    return 1;
  }
  WGPUQueue queue = wgpuDeviceGetQueue(dev);
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);

  /* a DataTexture of FloatType: black, white */
  static const float texels[8] = { 0, 0, 0, 1, 1, 1, 1, 1 };
  t3_texture *data = t3_data_texture_new_typed(2, 1, texels, T3_FLOAT_TYPE);
  data->mag_filter = data->min_filter = T3_LINEAR;
  /* a render target of FloatType, 2 x 1, its right texel drawn white over black */
  t3_render_target_options o = t3_render_target_options_default();
  o.type = T3_FLOAT_TYPE;
  o.depth_buffer = false;
  t3_render_target *rt = t3_render_target_new(2, 1, &o);
  t3_scene *rs = t3_scene_new();
  rs->has_background = true;
  rs->background = t3_color_hex(0x000000);
  t3_geometry *half = t3_plane_geometry_new(1, 2, 1, 1);
  t3_material *white = t3_mesh_basic_material_new(0xffffff);
  t3_mesh *hm = t3_mesh_new(half, white);
  t3_object_set_position(hm, 0.5f, 0, 0);
  t3_object_add(&rs->base, hm);
  t3_camera *ocam = t3_orthographic_camera_new(-1, 1, 1, -1, 0.1f, 10);
  t3_object_set_position(ocam, 0, 0, 5);

  /* the picture: one quad over the whole view with the texture as its map, on blue */
  t3_scene *s = t3_scene_new();
  s->has_background = true;
  s->background = t3_color_hex(0x0000ff);
  t3_geometry *full = t3_plane_geometry_new(2, 2, 1, 1);
  t3_material *mat = t3_mesh_basic_material_new(0xffffff);
  t3_mesh *quad = t3_mesh_new(full, mat);
  t3_object_add(&s->base, quad);

  uint8_t *px = malloc(W * H * 4);
  int fails = 0;
  const char *names[2] = { "a DataTexture of FloatType", "a render target of FloatType" };
  for (int leg = 0; leg < 2; leg++) {
    int before = errors;
    if (leg == 1) {
      t3_renderer_set_render_target(r, rt);
      t3_renderer_render(r, rs, ocam);
      t3_renderer_set_render_target(r, NULL);
    }
    t3_material_set_map(mat, leg == 0 ? data : rt->texture);
    t3_renderer_render(r, s, ocam);
    t3_renderer_wgpu_submit(r);
    if (!t3_renderer_wgpu_read(r, px)) { fprintf(stderr, "read back failed\n"); return 1; }
    int levels, clear;
    survey(px, &levels, &clear);
    int errs = errors - before;
    printf("%s, %s float32-filterable: %d WebGPU error(s), %d grey levels across the middle row, %d background pixels\n",
           names[leg], feature ? "with" : "without", errs, levels, clear);
    if (errs) { printf("FAIL  %s: %d WebGPU error(s)\n", names[leg], errs); fails++; }
    if (clear > W / 8) { printf("FAIL  %s: the quad was not drawn (%d background pixels in the row)\n", names[leg], clear); fails++; }
    else if (feature && levels < 8) { printf("FAIL  %s: not filtered with float32-filterable (%d levels)\n", names[leg], levels); fails++; }
    else if (!feature && levels != 2) { printf("FAIL  %s: not read nearest without float32-filterable (%d levels)\n", names[leg], levels); fails++; }
  }
  free(px);
  t3_material_set_map(mat, NULL);
  t3_release(quad); t3_release(full); t3_release(mat); t3_release(s);
  t3_release(hm); t3_release(half); t3_release(white); t3_release(rs); t3_release(ocam);
  t3_release(rt); t3_release(data);
  t3_renderer_destroy(r);
  wgpuQueueRelease(queue);
  wgpuDeviceRelease(dev);
  wgpuAdapterRelease(ad);
  wgpuInstanceRelease(inst);
  if (!fails) puts("test_wgpu_float_filter: ok");
  return fails ? 1 : 0;
}
