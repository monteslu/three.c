/* WebGPU: an InstancedMesh partly in view draws only the runs of its instances in view (t3__instance_runs), the
 * colour pass and the shadow pass alike, and the picture is the one every instance draws, byte for byte. The scene: a
 * lit floor, a grid of 1,600 boxes (blocks of 32 instances) and a row of 40 (single instances) that the camera sees
 * a part of, a shadow-casting sun, two frames, then the camera turned and the grid's matrices changed. Each frame
 * is drawn with the runs off (the reference) and on; the runs must leave instances out (render info
 * instances_culled). The control (T3_TEST_CONTROL=1) shrinks the spheres the runs test (instances in view left out)
 * and must fail.
 * cc ... -DT3_WGPU -I include -I src -I <dawn>/include test/test_instance_runs.c build/native-wgpu/libthree.a
 *   -L<dawn>/lib -lwebgpu_dawn -lEGL -lGLESv2 -lz -lm   (exit 77 without a WebGPU adapter) */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

void t3__instance_runs_test(int mode);   /* (src/internal.h) */

#define W 256
#define H 160

static int fails;
static void check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

static WGPUInstance inst;
static WGPUDevice dev;
static WGPUQueue queue;
static int wgpu_errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (wgpu_errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static int setup(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL; int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_HighPerformance };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) return 77;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  done = 0;
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) return 77;
  queue = wgpuDeviceGetQueue(dev);
  return 0;
}

static t3_scene *scene;
static t3_camera *cam;
static t3_instanced_mesh *grid;

static void grid_matrices(float lift) {
  int k = 0;
  for (int z = 0; z < 40; z++)
    for (int x = 0; x < 40; x++, k++) {
      t3_mat4 m;
      float s = 0.6f + 0.3f * (float)((x * 7 + z * 3) % 5) / 4.0f;
      t3_mat4_compose(&m, t3_v3(-20 + (float)x, 0.5f * s + lift * (float)(k % 3), -20 + (float)z), (t3_quat){ 0, 0, 0, 1 }, t3_v3(s, s, s));
      t3_instanced_mesh_set_matrix_at(grid, k, &m);
    }
}
static void build(void) {
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 80);
  t3_object_set_position(cam, -6, 5, 6);
  t3_object_look_at(cam, -2, 0, -2);
  t3_light *sun = t3_directional_light_new(0xfff0e0, 1.5f);
  t3_object_set_position(sun, 3, 8, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_light *amb = t3_ambient_light_new(0x404050, 1);
  t3_object_add(&scene->base, amb);
  t3_release(amb);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(60, 60, 1, 1), t3_mesh_standard_material_new(0xa0a0a0));
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_release(floor);
  t3_material *bm = t3_mesh_standard_material_new(0xc08040);
  grid = t3_instanced_mesh_new(t3_box_geometry_new(0.8f, 0.8f, 0.8f, 1, 1, 1), bm, 1600);
  grid->mesh.base.cast_shadow = grid->mesh.base.receive_shadow = true;
  grid_matrices(0);
  t3_object_add(&scene->base, grid);
  t3_instanced_mesh *row = t3_instanced_mesh_new(t3_sphere_geometry_new(0.4f, 12, 8), t3_mesh_standard_material_new(0x4080c0), 40);
  row->mesh.base.cast_shadow = true;
  for (int i = 0; i < 40; i++) {
    t3_mat4 m;
    t3_mat4_compose(&m, t3_v3(-20 + (float)i, 1.6f, 1.5f), (t3_quat){ 0, 0, 0, 1 }, t3_v3(1, 1, 1));
    t3_instanced_mesh_set_matrix_at(row, i, &m);
  }
  t3_object_add(&scene->base, row);
  t3_release(row);
}

static uint8_t ref[W * H * 4], got[W * H * 4];
static unsigned render(t3_renderer *r, int mode, uint8_t *out) {
  t3__instance_runs_test(mode);
  t3_renderer_render(r, scene, cam);
  t3_renderer_wgpu_submit(r);
  t3_renderer_wgpu_read(r, out);
  return t3_renderer_info(r)->instances_culled;
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_instance_runs: no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  bool control = getenv("T3_TEST_CONTROL") && atoi(getenv("T3_TEST_CONTROL"));
  build();
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  char what[160];
  for (int f = 0; f < 4; f++) {
    if (f == 2) { t3_object_look_at(cam, 4, 0, -8); grid_matrices(0.25f); }
    render(r, 0, ref);
    unsigned culled = render(r, control ? 2 : 1, got);
    size_t diff = 0;
    for (size_t i = 0; i < sizeof ref; i += 4) diff += memcmp(ref + i, got + i, 4) != 0;
    snprintf(what, sizeof what, "frame %d: the runs draw the picture every instance draws (%zu pixels differ)", f, diff);
    check(diff == 0, what);
    snprintf(what, sizeof what, "frame %d: instances out of view left out (%u)", f, culled);
    check(culled > 0, what);
  }
  size_t lit = 0;
  for (size_t i = 0; i < sizeof ref; i += 4) lit += ref[i] != ref[0] || ref[i + 1] != ref[1];
  check(lit > W * H / 8, "the picture has the boxes in it");
  check(!wgpu_errors, "no WebGPU errors");
  t3_renderer_destroy(r);
  if (fails) return 1;
  puts("ok test_instance_runs: InstancedMeshes partly in view draw their runs in view, the same picture byte for byte");
  return 0;
}
