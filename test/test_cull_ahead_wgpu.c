/* WebGPU: the camera's tests made ahead (t3_renderer_cull_ahead) for the blocks of instances an InstancedMesh draws in
 * runs. Four InstancedMeshes of 1,200 boxes (blocks of 8, super-blocks of 64) under a sun,
 * behind an occlusion depth of a wall with a hole, two fleets moving every frame, the camera moving; each frame rendered
 * with nothing ahead (the reference) and with a run on a thread of its own, its parts on three more, run to its end and read by the
 * render. The pictures and the occlusion counts must be the same, and the render must have
 * read instance-block answers. The control (T3_TEST_CULL_AHEAD_WRONG=1: every answer read as hidden) must draw them
 * apart. Exits 77 without an adapter. */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"
#include "gen/programs.h"

#define W 128
#define H 96
#define D 24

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
#else
static int setup(void) { return 77; }
#endif

static pthread_t th;
static int th_on;
static void *th_run(void *r) { t3_renderer_cull_ahead_run(r); return NULL; }
static void th_wait(void *u) { (void)u; if (th_on) pthread_join(th, NULL); th_on = 0; }
struct part { t3_cull_part_fn fn; void *ctx; int b, e; };
static void *part_run(void *p) { struct part *q = p; q->fn(q->b, q->e, q->ctx); return NULL; }
static void pfor(int count, int min, t3_cull_part_fn fn, void *ctx, void *user) {
  (void)min, (void)user;
  pthread_t t[3];
  struct part q[3];
  for (int i = 0; i < 3; i++) { q[i] = (struct part){ fn, ctx, count * i / 3, count * (i + 1) / 3 }; pthread_create(&t[i], NULL, part_run, &q[i]); }
  for (int i = 0; i < 3; i++) pthread_join(t[i], NULL);
}
static int differ(const uint8_t *a, const uint8_t *b) { int n = 0; for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i]; return n; }

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_cull_ahead_wgpu: no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
#ifdef T3_WGPU
  t3_scene *scene = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(55, (float)W / H, 0.1f, 120);
  t3_light *amb = t3_ambient_light_new(0x404040, 1), *sun = t3_directional_light_new(0xffffff, 1.5f);
  t3_object_set_position(sun, 4, 10, 3);
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_material *mats[4];
  for (int k = 0; k < 4; k++) mats[k] = t3_mesh_standard_material_new(0x806040u + 0x203050u * (unsigned)k);
  t3_geometry *g = t3_box_geometry_new(0.5f, 1.5f, 0.5f, 1, 1, 1);
  t3_instanced_mesh *ims[4];
  for (int k = 0; k < 4; k++) {
    ims[k] = t3_instanced_mesh_new(g, mats[k], 1200);
    ims[k]->mesh.base.cast_shadow = true;
    for (int i = 0; i < 1200; i++) {
      t3_mat4 m; t3_mat4_identity(&m);
      m.e[12] = (float)(i % 40) * 1.2f - 24 + k * 0.4f; m.e[13] = 0.75f; m.e[14] = -(float)(i / 40) * 1.5f - 4 - k * 0.6f;
      t3_instanced_mesh_set_matrix_at(ims[k], i, &m);
    }
    t3_object_add(&scene->base, ims[k]);
  }
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  static float wall[D * D];
  for (int y = 0; y < D; y++)
    for (int x = 0; x < D; x++) wall[y * D + x] = (x > D / 3 && x < 2 * D / 3 && y > D / 4 && y < 3 * D / 4) ? 1e30f : 18;
  t3_occlusion oc = { .camera = cam, .depth = wall, .w = D, .h = D, .grow = 0.2f, .margin = 0.02f, .dilate = 1 };
  static uint8_t a[W * H * 4], b[W * H * 4];
  int bad = 0, read = 0;
  for (int f = 0; f < 8; f++) {
    t3_object_set_position(cam, -3 + 0.5f * f, 4, 10 - 0.3f * f);
    t3_object_look_at(cam, 0, 1, -30);
    t3_object_update_matrix_world(cam, false);
    if (f == 0 || f == 5) {
      t3_mat4_multiply(&oc.view_proj, &cam->projection_matrix, &cam->matrix_world_inverse);
      t3_renderer_set_occlusion(r, &oc);
    }
    for (int k = 0; k < 2; k++) {
      for (int i = 0; i < 1200; i += 5) ((float *)ims[k]->instance_matrix->array)[i * 16 + 12] += 0.3f;
      ims[k]->instance_matrix->version++;
    }
    t3_renderer_render(r, scene, cam); t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, a);
    unsigned ta, ca, tb, cb;
    t3_renderer_occlusion_stats(r, &ta, &ca);
    if (t3_renderer_cull_ahead(r, scene, cam, th_wait, f % 2 ? pfor : NULL, NULL)) {
      th_on = 1;
      pthread_create(&th, NULL, th_run, r);
      pthread_join(th, NULL);   /* (the run to its end: every block answered) */
      th_on = 0;
    }
    t3_renderer_render(r, scene, cam); t3_renderer_wgpu_submit(r); t3_renderer_wgpu_read(r, b);
    t3_renderer_occlusion_stats(r, &tb, &cb);
    unsigned s8[8];
    t3_renderer_cull_ahead_stats(r, s8);
    read += s8[3];
    int d = differ(a, b);
    if (d || ta != tb || ca != cb) printf("frame %d: %d bytes differ, occlusion %u/%u against %u/%u\n", f, d, ta, ca, tb, cb);
    bad += d != 0 || ta != tb || ca != cb;
  }
  if (!read) { puts("test_cull_ahead_wgpu: FAIL no instance-block answer read"); bad++; }
  printf("test_cull_ahead_wgpu: %d of 8 frames apart, %d block answers read%s\n", bad, read, bad ? "" : ", ok");
  return bad != 0 || wgpu_errors;
#endif
}
