/* The depth prepass with the depth programs (T3_PREPASS_DEPTH_PROGRAMS) inside the colour render
 * (t3_renderer_set_prepass_layers), WebGPU. A floor, four boxes, an InstancedMesh of two and an alpha-tested box (which
 * keeps its colour program in the prepass) under a sun casting PCF shadows. The picture with the prepass on (the
 * layer of every mesh) must be the one without it byte for byte over three frames: the depth programs write the colour
 * programs' depth to the bit (@invariant clip position), and the colour draws after them keep every pixel. The
 * prepass must have drawn the six opaque meshes that qualify with depth programs (t3_render_info.prepass_depth), and
 * none on a frame with it off.
 * The colour draws of the meshes the prepass drew write no depth (t3_render_info.prepass_loaded: the six opaque
 * meshes it drew; three.c's own tables have no depth program for the alpha-tested box, whose prepass draw is skipped), so their depth may be tested before their fragment programs run; with the InstancedMesh off the prepass's
 * layers (the prepass on layer 2, every other mesh on layers 1 and 2) it writes its own depth and the picture is still the one without a prepass.
 * The control (T3_TEST_PREPASS_PLAIN_CASTER=1) draws every mesh's prepass with the plain depth program, the
 * InstancedMesh's too, whose depth then lands where its instances are not: the picture must change.
 * T3_TEST_PREPASS_LOADED_ALL=1 (a control) leaves the depth unwritten by every opaque colour draw, the InstancedMesh's
 * off the prepass too: the picture must change. T3_TEST_PREPASS_DEPTH_WRITE=1 (a control) writes depth as before: no
 * draw counted as loaded, and the test fails.
 *
 * WebGPU: cc -std=c99 -O2 -D_POSIX_C_SOURCE=200809L -DT3_WGPU -I include -I src -I <dawn>/include test/test_prepass_depth.c \
 *           build/native-wgpu/libthree.a -L<dawn>/lib -lwebgpu_dawn -lEGL -lGLESv2 -lz -lm
 * Exits 0 on success, 77 when no WebGPU adapter is available (or built for GLES, which has no inline prepass). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"

#define W 160
#define H 120

#ifndef T3_WGPU
int main(void) { puts("test_prepass_depth: WebGPU only, skipped"); return 77; }
#else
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
static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL (webgpu): "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_scene *scene;
static t3_camera *cam;
static void render(t3_renderer *r, uint8_t *px) {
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
  int st = setup();
  if (st == 77) { puts("test_prepass_depth: no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  uint8_t cut[8 * 8 * 4];
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    cut[i * 4] = 220; cut[i * 4 + 1] = 160; cut[i * 4 + 2] = 90; cut[i * 4 + 3] = on ? 255 : 0;
  }
  t3_texture *holes = t3_data_texture_new(8, 8, cut);
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(45, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0.5f, 4, 7);
  t3_object_look_at(cam, 0, 0.5f, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_material *floor_m = t3_mesh_standard_material_new(0xb0b0b0);
  t3_mesh *floor = t3_mesh_new(t3_plane_geometry_new(10, 10, 1, 1), floor_m);
  floor->base.receive_shadow = true;
  t3_object_set_rotation(floor, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, floor);
  t3_geometry *g = t3_box_geometry_new(0.9f, 0.9f, 0.9f, 1, 1, 1);
  for (int i = 0; i < 4; i++) {
    t3_material *m = t3_mesh_standard_material_new(0xffffff - (uint32_t)i * 0x182030);
    m->roughness = 0.3f + 0.15f * (float)i;
    t3_mesh *b = t3_mesh_new(g, m);
    t3_object_set_position(b, -3 + 2 * (float)i, 0.5f, -0.5f * (float)(i & 1));
    t3_object_set_rotation(b, 0, 0.4f * (float)i, 0);
    b->base.cast_shadow = b->base.receive_shadow = true;
    t3_object_add(&scene->base, b);
    t3_release(b);
  }
  t3_material *im_m = t3_mesh_standard_material_new(0x60a0e0);
  t3_instanced_mesh *im = t3_instanced_mesh_new(g, im_m, 2);
  for (int i = 0; i < 2; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = -1.2f + 2.6f * (float)i; m.e[13] = 0.5f; m.e[14] = 1.6f;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  t3_object_add(&scene->base, im);
  t3_release(im);
  t3_material *cut_m = t3_mesh_standard_material_new(0xffffff);
  t3_material_set_map(cut_m, holes);
  cut_m->alpha_test = 0.5f;
  cut_m->side = T3_DOUBLE_SIDE;
  t3_mesh *cb = t3_mesh_new(g, cut_m);
  t3_object_set_position(cb, 0.3f, 1.4f, 0.8f);
  t3_object_add(&scene->base, cb);
  t3_release(cb);

  static uint8_t ref[3][W * H * 4], pre[3][W * H * 4];
  t3_renderer *rr = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(rr, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_shadow_map(rr, true, T3_PCF_SHADOW_MAP);
  for (int f = 0; f < 3; f++) render(rr, ref[f]);
  CHECK(t3_renderer_info(rr)->prepass_depth == 0, "%u prepass draws with the prepass off", t3_renderer_info(rr)->prepass_depth);
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_prepass_layers(r, 1);
  CHECK(t3_renderer_get_prepass_layers(r) == 1, "the layers read back as %u", t3_renderer_get_prepass_layers(r));
  for (int f = 0; f < 3; f++) {
    render(r, pre[f]);
    int d = differ(pre[f], ref[f]);
    CHECK(d == 0, "frame %d: the prepass draws %d bytes apart from no prepass", f, d);
    unsigned n = t3_renderer_info(r)->prepass_depth;
    CHECK(n == 6, "frame %d: %u prepass draws with depth programs (the floor, four boxes and the InstancedMesh: 6)", f, n);
    unsigned l = t3_renderer_info(r)->prepass_loaded;
    CHECK(l == 6, "frame %d: %u colour draws wrote no depth over the prepass (the six the prepass drew)", f, l);
  }
  /* the InstancedMesh off the prepass's layers: it draws its own depth in the colour pass */
  {
    t3_object **kids = scene->base.children;
    for (int i = 0; i < scene->base.child_count; i++) if (kids[i]->type != T3_INSTANCED_MESH) kids[i]->layers |= 2;
    t3_renderer_set_prepass_layers(r, 2);
    static uint8_t off[W * H * 4];
    render(r, off);
    render(r, off);
    int d = differ(off, ref[0]);
    CHECK(d == 0, "the InstancedMesh off the prepass: %d bytes apart from no prepass", d);
    unsigned l = t3_renderer_info(r)->prepass_loaded;
    CHECK(l == 5 || getenv("T3_TEST_PREPASS_LOADED_ALL"), "the InstancedMesh off the prepass: %u colour draws wrote no depth, 5 expected", l);
    for (int i = 0; i < scene->base.child_count; i++) kids[i]->layers = 1;
    t3_renderer_set_prepass_layers(r, 1);
  }
  CHECK(differ(ref[0], ref[1]) == 0, "the reference changes between frames");
  CHECK(!wgpu_errors, "%d WebGPU errors", wgpu_errors);
  /* (a picture with something in it: the boxes over the floor) */
  int lit = 0;
  for (int i = 0; i < W * H; i++) lit += ref[0][i * 4] > 40;
  CHECK(lit > W * H / 4, "the reference is nearly empty (%d lit pixels)", lit);
  t3_renderer_destroy(r);
  t3_renderer_destroy(rr);
  if (failures) { fprintf(stderr, "test_prepass_depth: %d failure(s)\n", failures); return 1; }
  puts("ok test_prepass_depth (webgpu)");
  return 0;
}
#endif
