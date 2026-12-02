/* WebGPU: the table of vertex buffers by handle (what every buffer set looks up) grows with the buffers in it. 3000
 * InstancedMeshes, each with an instance buffer of its own, in a grid in view (thousands of buffers: the table grows
 * several times), drawn; then a third of them removed and freed (their buffers leave the table) and the matrices of
 * another third moved (their buffers written again), and drawn again. The pictures must be those of a fresh renderer
 * drawing the same scene, byte for byte, with no WebGPU error.
 * The control (T3_TEST_CONTROL=1) moves one more mesh before the last render only, and must fail.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 128
#define H 96
#define N 3000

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

static WGPUDevice dev;
static WGPUQueue queue;
static t3_scene *scene;
static t3_camera *cam;
static t3_geometry *geo;
static t3_material *mat;
static t3_instanced_mesh *mesh[N];

static void place(t3_instanced_mesh *im, float x, float y) {
  t3_mat4 m;
  t3_mat4_identity(&m);
  m.e[12] = x; m.e[13] = y;
  t3_instanced_mesh_set_matrix_at(im, 0, &m);
}
static void grid(int i, float dy) { place(mesh[i], -6 + 0.2f * (i % 60), -4.5f + 0.2f * (i / 60) + dy); }

static t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
static void draw(t3_renderer *r, uint8_t *px) {
  t3_renderer_render(r, scene, cam);
  t3_renderer_wgpu_submit(r);
  t3_renderer_wgpu_read(r, px);
}
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

int main(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL;
  int done = 0;
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_LowPower, .featureLevel = WGPUFeatureLevel_Compatibility };
  wgpuInstanceRequestAdapter(inst, &ao, (WGPURequestAdapterCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = adapter_cb, .userdata1 = &ad, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!ad) { puts("no WebGPU adapter"); return 77; }
  done = 0;
  WGPUDeviceDescriptor dd = { .uncapturedErrorCallbackInfo = { .callback = error_cb } };
  wgpuAdapterRequestDevice(ad, &dd, (WGPURequestDeviceCallbackInfo){ .mode = WGPUCallbackMode_AllowProcessEvents, .callback = device_cb, .userdata1 = &dev, .userdata2 = &done });
  while (!done) wgpuInstanceProcessEvents(inst);
  if (!dev) { puts("no WebGPU device"); return 77; }
  queue = wgpuDeviceGetQueue(dev);
  bool control = getenv("T3_TEST_CONTROL") != NULL;

  scene = t3_scene_new();
  scene->has_background = true;
  scene->background = t3_color_hex(0x203040);
  cam = t3_perspective_camera_new(60, (float)W / H, 0.1f, 100);
  t3_object_set_position(cam, 0, 0, 9);
  t3_object_look_at(cam, 0, 0, 0);
  geo = t3_box_geometry_new(0.15f, 0.15f, 0.15f, 1, 1, 1);
  mat = t3_mesh_basic_material_new(0xffffff);
  for (int i = 0; i < N; i++) {
    mesh[i] = t3_instanced_mesh_new(geo, mat, 1);
    grid(i, 0);
    t3_instanced_mesh_set_color_at(mesh[i], 0, t3_color_hex((unsigned)(0x203040 + i * 0x010307) & 0xffffff));
    t3_object_add(&scene->base, mesh[i]);
  }
  static uint8_t a1[W * H * 4], a2[W * H * 4], b1[W * H * 4], b2[W * H * 4];
  t3_renderer *r = renderer();
  draw(r, a1);
  int fails = 0;
  if (t3_renderer_info(r)->calls < N) { printf("FAIL  %u draws, not one for each of the %d meshes\n", t3_renderer_info(r)->calls, N); fails++; }
  t3_renderer *f = renderer();
  draw(f, b1);
  t3_renderer_destroy(f);
  int d = differ(a1, b1);
  if (d) { printf("FAIL  the first picture differs from a fresh renderer's (%d bytes)\n", d); fails++; }
  /* a third removed and freed, a third moved */
  for (int i = 0; i < N; i += 3) {
    t3_object_remove(&scene->base, mesh[i]);
    t3_release(mesh[i]);
    mesh[i] = NULL;
  }
  for (int i = 1; i < N; i += 3) { grid(i, 0.1f); mesh[i]->instance_matrix->version++; }
  draw(r, a2);
  if (control) { grid(2, 0.5f); mesh[2]->instance_matrix->version++; }
  f = renderer();
  draw(f, b2);
  t3_renderer_destroy(f);
  d = differ(a2, b2);
  if (d) { printf("FAIL  after the removals and moves the picture differs from a fresh renderer's (%d bytes)\n", d); fails++; }
  d = differ(a1, a2);
  if (!d) { printf("FAIL  the removals and moves changed nothing\n"); fails++; }
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  t3_renderer_destroy(r);
  for (int i = 0; i < N; i++) if (mesh[i]) t3_release(mesh[i]);
  t3_release(geo); t3_release(mat); t3_release(cam); t3_release(scene);
  if (!fails) printf("test_wgpu_many_buffers: %d instanced meshes with buffers of their own, a third freed and a third moved: ok\n", N);
  return fails ? 1 : 0;
}
