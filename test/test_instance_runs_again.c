/* WebGPU: one render drawn twice draws the same picture. A shadow-casting sun over six InstancedMeshes of 400 boxes, the
 * camera moved between frames, each frame rendered twice: the second render's picture must be the first's byte for
 * byte. 0.187.54 drew them apart: a render's instance runs were kept under a key of its stamp | 1, which two stamps
 * share, so a render could take the runs the render before had found for another view (and a shadow pass wrote over
 * the kept runs). The control (T3_TEST_IRUNS_KEY_OLD=1: the old key) must draw them apart. Exits 77 without an adapter. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

#define W 128
#define H 96

#ifdef T3_WGPU
#include <webgpu/webgpu.h>
static WGPUInstance inst;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static int wgpu_errors;
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (wgpu_errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static WGPUDevice dev;
static WGPUQueue queue;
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
static __attribute__((unused)) t3_renderer *renderer(void) {
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  return r;
}
static __attribute__((unused)) void read_frame(t3_renderer *r, uint8_t *px) { t3_renderer_wgpu_read(r, px); }
#define BACKEND "webgpu"
#endif
static int differ(const uint8_t *a, const uint8_t *b) { int n = 0; for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i]; return n; }
int main(void) {
  int st = setup();
  if (st == 77) { puts("test_instance_runs_again: no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  t3_scene *scene = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 80);
  t3_light *amb = t3_ambient_light_new(0x404040, 1), *sun = t3_directional_light_new(0xffffff, 1.5f);
  t3_object_set_position(sun, 4, 10, 3);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_material *mat = t3_mesh_standard_material_new(0xccbbaa);
  t3_geometry *g = t3_box_geometry_new(0.5f, 1.5f, 0.5f, 1, 1, 1), *pg = t3_plane_geometry_new(40, 40, 1, 1);
  t3_mesh *ground = t3_mesh_new(pg, mat);
  t3_object_set_rotation(ground, -1.5708f, 0, 0);
  ground->base.receive_shadow = true;
  t3_object_add(&scene->base, ground);
  for (int k = 0; k < 6; k++) {
    t3_instanced_mesh *im = t3_instanced_mesh_new(g, mat, 400);
    im->mesh.base.cast_shadow = im->mesh.base.receive_shadow = true;
    for (int i = 0; i < 400; i++) {
      t3_mat4 m; t3_mat4_identity(&m);
      m.e[12] = (float)(i % 20) * 1.8f - 18 + k * 0.3f; m.e[13] = 0.75f; m.e[14] = (float)(i / 20) * 1.8f - 18;
      t3_instanced_mesh_set_matrix_at(im, i, &m);
    }
    t3_object_add(&scene->base, im);
  }
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  static uint8_t a[W * H * 4], b[W * H * 4];
  int bad = 0;
  for (int f = 0; f < 8; f++) {
    t3_object_set_position(cam, -10 + 2.5f * f, 6, 14 - f);
    t3_object_look_at(cam, 0, 0, 0);
    t3_renderer_render(r, scene, cam); t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, a);
    t3_renderer_render(r, scene, cam); t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, b);
    int d = differ(a, b);
    if (d) printf("frame %d: %d bytes differ between two renders\n", f, d);
    bad += d != 0;
  }
  printf("test_instance_runs_again: %d of 8 frames drew two renders apart%s\n", bad, bad ? "" : ", ok");
  return bad != 0;
}
