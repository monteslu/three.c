/* WebGPU: a draw whose per-draw uniform block holds what was last streamed for its program keeps that block's
 * offset, so its bind group set is skipped. 60 InstancedMeshes placed by their instances (identity world matrices)
 * under one of three materials of one program, in an order that alternates materials, plus plain meshes, casting
 * shadows: the picture must be the same byte for byte as with every block streamed (T3_TEST_WGPU_BLOCKS=1), in fewer
 * pass sets, with no WebGPU error.
 *   ./test_wgpu_block_keep --write <file>     (with T3_TEST_WGPU_BLOCKS=1)
 *   ./test_wgpu_block_keep --compare <file>
 * The control (T3_TEST_WGPU_BLOCKS=2 with --compare) keeps every changed block without comparing it, so draws read
 * other draws' values, and must fail.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 128
#define H 96

void t3__wgpu_counters(t3_renderer *r, unsigned out[3]);

static WGPUInstance inst;
static int errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}

int main(int argc, char **argv) {
  if (argc < 3 || (strcmp(argv[1], "--write") && strcmp(argv[1], "--compare"))) {
    fprintf(stderr, "usage: test_wgpu_block_keep --write|--compare <file>\n");
    return 2;
  }
  bool write = !strcmp(argv[1], "--write");
  inst = wgpuCreateInstance(NULL);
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

  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_scene *s = t3_scene_new();
  s->has_background = true;
  s->background = t3_color_hex(0x203040);
  t3_camera *cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 100);
  t3_object_set_position(cam, 0, 4, 8);
  t3_object_look_at(cam, 0, 0, 0);
  t3_renderer_set_auto_instancing(r, false);
  t3_light *amb = t3_ambient_light_new(0x404050, 0.5f);
  t3_object_add(&s->base, amb);
  t3_light *sun = t3_directional_light_new(0xffffff, 2.5f);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&s->base, sun);

  t3_geometry *geos[2] = { t3_box_geometry_new(0.5f, 0.5f, 0.5f, 1, 1, 1), t3_sphere_geometry_new(0.3f, 12, 8) };
  t3_material *mats[3] = { t3_mesh_standard_material_new(0xd08040), t3_mesh_standard_material_new(0x60c070), t3_mesh_standard_material_new(0x5070e0) };
  t3_object *objs[80];
  int nm = 0;
  for (int i = 0; i < 60; i++) {
    t3_instanced_mesh *im = t3_instanced_mesh_new(geos[0], mats[(i / 2) % 3], 2);
    for (int k = 0; k < 2; k++) {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = -3.0f + (i % 10) * 0.65f; m.e[13] = 0.3f + k * 0.6f; m.e[14] = -2.5f + (i / 10) * 0.9f;
      t3_instanced_mesh_set_matrix_at(im, k, &m);
    }
    im->mesh.base.cast_shadow = true;
    t3_object_add(&s->base, im);
    objs[nm++] = &im->mesh.base;
  }
  for (int i = 0; i < 12; i++) {
    t3_mesh *m = t3_mesh_new(geos[1], mats[i % 3]);
    m->base.cast_shadow = true;
    t3_object_set_position(m, -3.0f + i * 0.55f, 1.6f, 1.0f);
    t3_object_add(&s->base, m);
    objs[nm++] = &m->base;
  }
  t3_geometry *pg = t3_plane_geometry_new(12, 12, 1, 1);
  t3_material *pm = t3_mesh_standard_material_new(0x909090);
  t3_mesh *plane = t3_mesh_new(pg, pm);
  plane->base.receive_shadow = true;
  t3_object_set_rotation(plane, -1.5707964f, 0, 0);
  t3_object_add(&s->base, plane);

  uint8_t *px = malloc(W * H * 4);
  unsigned c0[3], c1[3];
  t3_renderer_render(r, s, cam);
  t3__wgpu_counters(r, c0);
  t3_renderer_render(r, s, cam);
  t3_renderer_wgpu_submit(r);
  t3__wgpu_counters(r, c1);
  unsigned sets = c1[1] - c0[1];
  if (!t3_renderer_wgpu_read(r, px)) { fprintf(stderr, "read back failed\n"); return 1; }
  int fails = 0;
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  int lit = 0;
  for (int i = 0; i < W * H; i++) lit += px[i * 4] != 0x20 || px[i * 4 + 1] != 0x30;
  if (lit < W * H / 4) { printf("FAIL  the picture is mostly background (%d pixels)\n", lit); fails++; }
  if (write) {
    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(&sets, sizeof sets, 1, f) != 1 || fwrite(px, W * H * 4, 1, f) != 1) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fclose(f);
    printf("every block streamed: %u pass sets in the frame\n", sets);
  } else {
    FILE *f = fopen(argv[2], "rb");
    unsigned want_sets = 0;
    uint8_t *ref = malloc(W * H * 4);
    if (!f || fread(&want_sets, sizeof want_sets, 1, f) != 1 || fread(ref, W * H * 4, 1, f) != 1) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    fclose(f);
    int diff = 0;
    for (int i = 0; i < W * H * 4; i++) diff += px[i] != ref[i];
    printf("blocks kept: %u pass sets in the frame (every block streamed: %u), %d bytes differ\n", sets, want_sets, diff);
    if (diff) { printf("FAIL  the picture differs from the one with every block streamed (%d bytes)\n", diff); fails++; }
    if (!(sets < want_sets)) { printf("FAIL  no fewer pass sets than with every block streamed\n"); fails++; }
    free(ref);
  }
  free(px);
  for (int i = 0; i < nm; i++) t3_release(objs[i]);
  for (int i = 0; i < 2; i++) t3_release(geos[i]);
  for (int i = 0; i < 3; i++) t3_release(mats[i]);
  t3_release(plane); t3_release(pg); t3_release(pm);
  t3_release(amb); t3_release(sun); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_wgpu_block_keep: ok");
  return fails ? 1 : 0;
}
