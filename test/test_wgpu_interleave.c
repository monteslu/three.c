/* WebGPU: a geometry's static float attributes (position, normal, uv, colour, ...) are bound as one interleaved
 * vertex buffer (t3_wgpu_geometry_interleaved) instead of a buffer each. The picture must be the same byte for byte
 * as with every attribute in its own buffer (T3_TEST_WGPU_SEPARATE=1), with fewer pass sets, and no WebGPU error.
 * The scene: a lit, shadowed MeshStandardMaterial box (position, normal, uv), a MeshLambertMaterial sphere with
 * vertex colours, an InstancedMesh (its instance matrices a buffer of their own), a mesh whose normal is replaced
 * after the first frame (its interleaved buffer made again) and a MeshBasicMaterial plane; the shadow casters read
 * the interleaved buffer for position alone.
 *
 *   ./test_wgpu_interleave --write <file>     (with T3_TEST_WGPU_SEPARATE=1): the picture and the set count
 *   ./test_wgpu_interleave --compare <file>   the same render interleaved, compared with the file
 * The control (T3_TEST_CONTROL=1 with --compare) moves the camera a little and must fail.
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
    fprintf(stderr, "usage: test_wgpu_interleave --write|--compare <file>\n");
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
  t3_object_set_position(cam, getenv("T3_TEST_CONTROL") && !write ? 0.3f : 0, 3, 8);
  t3_object_look_at(cam, 0, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x404050, 0.5f);
  t3_object_add(&s->base, amb);
  t3_light *sun = t3_directional_light_new(0xffffff, 2.5f);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&s->base, sun);

  t3_geometry *bg = t3_box_geometry_new(1.5f, 1.5f, 1.5f, 1, 1, 1);
  t3_material *bm = t3_mesh_standard_material_new(0xd08040);
  t3_mesh *box = t3_mesh_new(bg, bm);
  box->base.cast_shadow = true;
  t3_object_set_position(box, -1.5f, 0.75f, 0);
  t3_object_set_rotation(box, 0.3f, 0.6f, 0);
  t3_object_add(&s->base, box);

  t3_geometry *sg = t3_sphere_geometry_new(0.9f, 24, 16);
  {
    int n = sg->attributes[T3_ATTR_POSITION]->count;
    float *c = malloc((size_t)n * 3 * sizeof *c);
    const float *p = sg->attributes[T3_ATTR_POSITION]->array;
    for (int i = 0; i < n; i++) { c[i * 3] = 0.5f + p[i * 3] * 0.5f; c[i * 3 + 1] = 0.5f + p[i * 3 + 1] * 0.5f; c[i * 3 + 2] = 0.8f; }
    t3_geometry_set_attribute(sg, T3_ATTR_COLOR, t3_attribute_new(T3_FLOAT32, c, n, 3));
    free(c);
  }
  t3_material *sm = t3_mesh_lambert_material_new(0xffffff);
  sm->vertex_colors = true;
  t3_mesh *sphere = t3_mesh_new(sg, sm);
  sphere->base.cast_shadow = true;
  t3_object_set_position(sphere, 1.5f, 0.9f, 0);
  t3_object_add(&s->base, sphere);

  t3_geometry *ig = t3_box_geometry_new(0.4f, 0.4f, 0.4f, 1, 1, 1);
  t3_material *im_m = t3_mesh_standard_material_new(0x60c070);
  t3_instanced_mesh *im = t3_instanced_mesh_new(ig, im_m, 5);
  for (int i = 0; i < 5; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = -2 + i; m.e[13] = 0.2f; m.e[14] = 2;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  t3_object_add(&s->base, im);

  /* a mesh whose normal attribute is replaced after the first frame */
  t3_geometry *cg = t3_box_geometry_new(0.8f, 0.8f, 0.8f, 1, 1, 1);
  t3_material *cm = t3_mesh_standard_material_new(0x8080ff);
  t3_mesh *changing = t3_mesh_new(cg, cm);
  t3_object_set_position(changing, 0, 0.4f, -2);
  t3_object_add(&s->base, changing);

  t3_geometry *pg = t3_plane_geometry_new(10, 10, 1, 1);
  t3_material *pm = t3_mesh_standard_material_new(0x909090);
  t3_mesh *plane = t3_mesh_new(pg, pm);
  plane->base.receive_shadow = true;
  t3_object_set_rotation(plane, -1.5707964f, 0, 0);
  t3_object_add(&s->base, plane);

  uint8_t *px = malloc(W * H * 4);
  unsigned c0[3], c1[3];
  t3_renderer_render(r, s, cam);
  {
    /* the changing box's normals all point up from the second frame on */
    t3_attribute *old = cg->attributes[T3_ATTR_NORMAL];
    int n = old->count;
    float *nn = calloc((size_t)n * 3, sizeof *nn);
    for (int i = 0; i < n; i++) nn[i * 3 + 1] = 1;
    t3_geometry_set_attribute(cg, T3_ATTR_NORMAL, t3_attribute_new(T3_FLOAT32, nn, n, 3));
    free(nn);
  }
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
    printf("separate buffers: %u pass sets in the frame\n", sets);
  } else {
    FILE *f = fopen(argv[2], "rb");
    unsigned want_sets = 0;
    uint8_t *ref = malloc(W * H * 4);
    if (!f || fread(&want_sets, sizeof want_sets, 1, f) != 1 || fread(ref, W * H * 4, 1, f) != 1) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    fclose(f);
    int diff = 0;
    for (int i = 0; i < W * H * 4; i++) diff += px[i] != ref[i];
    printf("interleaved: %u pass sets in the frame (separate: %u), %d bytes differ\n", sets, want_sets, diff);
    if (diff) { printf("FAIL  the picture differs from the separate buffers' (%d bytes)\n", diff); fails++; }
    if (!(sets < want_sets)) { printf("FAIL  no fewer pass sets than with separate buffers\n"); fails++; }
    free(ref);
  }
  free(px);
  t3_release(box); t3_release(sphere); t3_release(im); t3_release(changing); t3_release(plane);
  t3_release(bg); t3_release(bm); t3_release(sg); t3_release(sm); t3_release(ig); t3_release(im_m);
  t3_release(cg); t3_release(cm); t3_release(pg); t3_release(pm);
  t3_release(amb); t3_release(sun); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_wgpu_interleave: ok");
  return fails ? 1 : 0;
}
