/* WebGPU instance records (src/gen_wgpu.c t3_wgpu_instance_record):
 *  - a record made again in place at its size writes only the rows its inputs' update ranges (or new rows) touched, where
 *    the record sat (its arena slot, or its own buffer once it keeps changing);
 *  - InstancedMeshes of other geometries sharing one instance attribute (a model's parts) share one record instead of
 *    making it again at each part's draw.
 * Two parts (boxes and spheres) draw one set of 300 instances with colours, casting the sun's shadow; over 14 frames a
 * few rows move (update ranges), all of them move, the count drops and grows, colours change, the shadow map is held
 * for two frames: every frame's picture must be the same byte for
 * byte as with the whole record written to a place taken again and a record per geometry (T3_TEST_IREC_ROWS=0
 * T3_TEST_IREC_GEOMETRY=1), with records written in part, and no WebGPU error.
 *   ./test_wgpu_irec_rows --write <file>     (the reference, with T3_TEST_IREC_ROWS=0 T3_TEST_IREC_GEOMETRY=1)
 *   ./test_wgpu_irec_rows --compare <file>
 * The last frame renders twice in one submit with rows moved between: the first render's draws must read the rows as
 * they were. The controls (with --compare) must fail: T3_TEST_IREC_ROWS=2 (the changed rows not written) and
 * T3_TEST_IREC_ROWS=3 (written in place into a slot a draw of this submit reads).
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 128
#define H 96
#define N 300
#define FRAMES 15   /* the last: two renders in one submit, rows moved between them */

uint32_t t3_wgpu_irec_partial_writes(void);

static void place(t3_instanced_mesh *im, int i, float t) {
  t3_mat4 m;
  t3_mat4_identity(&m);
  float s = 0.18f + 0.05f * (float)((i * 7) % 5) / 4;
  m.e[0] = m.e[5] = m.e[10] = s;
  m.e[12] = -4.0f + (float)(i % 20) * 0.42f + t;
  m.e[13] = 0.2f + 0.3f * (float)((i * 13) % 3);
  m.e[14] = -3.0f + (float)(i / 20) * 0.42f;
  t3_instanced_mesh_set_matrix_at(im, i, &m);
}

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
    fprintf(stderr, "usage: test_wgpu_irec_rows --write|--compare <file>\n");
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
  t3_scene *s = t3_scene_new();
  s->has_background = true;
  s->background = t3_color_hex(0x203040);
  t3_camera *cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 100);
  t3_object_set_position(cam, 0, 5, 7);
  t3_object_look_at(cam, 0, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x606070, 0.8f);
  t3_object_add(&s->base, amb);
  t3_light *sun = t3_directional_light_new(0xffffff, 2.0f);
  t3_object_set_position(sun, 3, 6, 2);
  t3_object_add(&s->base, sun);
  t3_geometry *box = t3_box_geometry_new(1, 1, 1, 1, 1, 1), *ball = t3_sphere_geometry_new(0.6f, 10, 6);
  t3_material *m1 = t3_mesh_standard_material_new(0xffffff), *m2 = t3_mesh_standard_material_new(0xc0c0c0);
  t3_instanced_mesh *a = t3_instanced_mesh_new(box, m1, N);
  for (int i = 0; i < N; i++) {
    place(a, i, 0);
    t3_instanced_mesh_set_color_at(a, i, (t3_color){ (float)(i % 3) / 2, (float)(i % 5) / 4, 0.5f });
  }
  t3_instanced_mesh *b = t3_instanced_mesh_new(ball, m2, N);
  t3_release(b->instance_matrix);
  b->instance_matrix = t3_retain(a->instance_matrix);   /* (the second part draws the first's instances, as a scatter's parts) */
  t3_release(b->instance_color);
  b->instance_color = t3_retain(a->instance_color);
  t3_object_add(&s->base, a);
  t3_object_add(&s->base, b);
  /* the sun's shadow map drawn from a's instances too, held (not drawn again) on frames 4 and 5 while rows move: drawn
   * again on frame 6 from the rows as they are */
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  sun->base.cast_shadow = true;
  a->mesh.base.cast_shadow = b->mesh.base.cast_shadow = true;
  t3_geometry *pg = t3_plane_geometry_new(14, 14, 1, 1);
  t3_material *pm = t3_mesh_standard_material_new(0x909090);
  t3_mesh *ground = t3_mesh_new(pg, pm);
  ground->base.receive_shadow = true;
  t3_object_set_rotation(ground, -1.5707964f, 0, 0);
  t3_object_set_position(ground, 0, -0.3f, 0);
  t3_object_add(&s->base, ground);
  /* a third mesh whose instances change once, in the last frame (its record still in its arena slot) */
  t3_instanced_mesh *c = t3_instanced_mesh_new(ball, m1, 60);
  for (int i = 0; i < 60; i++) place(c, i, -0.6f);
  t3_object_set_position(c, 0, 1.2f, 0);
  t3_object_add(&s->base, c);

  uint8_t *px = malloc((size_t)W * H * 4 * FRAMES);
  int fails = 0;
  for (int f = 0; f < FRAMES; f++) {
    if (f == FRAMES - 1) {
      /* two renders in one submit (a shadow pass, then the colour pass, in an embedder's one encoder), a few rows
       * moved between them: the first render's draws read the rows as they were, the second the moved ones (the
       * second draws over the first without clearing) */
      t3_renderer_wgpu_defer(r, true);
      t3_renderer_render(r, s, cam);
      for (int i = 40; i < 60; i++) place(a, i, 1.5f);
      a->instance_matrix->version++;
      t3_attribute_add_update_range(a->instance_matrix, 40, 20);
      for (int i = 10; i < 30; i++) place(c, i, 1.2f);
      c->instance_matrix->version++;
      t3_attribute_add_update_range(c->instance_matrix, 10, 20);
      t3_renderer_set_auto_clear(r, false);
      t3_renderer_render(r, s, cam);
      t3_renderer_set_auto_clear(r, true);
      t3_renderer_wgpu_defer(r, false);
      t3_renderer_wgpu_submit(r);
      if (!t3_renderer_wgpu_read(r, px + (size_t)f * W * H * 4)) { fprintf(stderr, "read back failed\n"); return 1; }
      continue;
    }
    t3_renderer_set_shadow_hold(r, f == 4 || f == 5);
    if (f > 0) {
      int lo = (f * 37) % (N - 20), n = f % 4 == 0 ? N : 6 + f;   /* a few rows, or every row */
      if (n == N) lo = 0;
      for (int i = lo; i < lo + n && i < N; i++) place(a, i, 0.05f * (float)f);
      a->instance_matrix->version++;
      t3_attribute_add_update_range(a->instance_matrix, lo, n < N - lo ? n : N - lo);
      if (f % 3 == 1) {   /* a colour changed */
        t3_instanced_mesh_set_color_at(a, (f * 11) % N, (t3_color){ 1, 0.1f, 0.1f });
        a->instance_color->version++;
        t3_attribute_add_update_range(a->instance_color, (f * 11) % N, 1);
      }
      a->count = b->count = f == 6 ? N / 2 : N;   /* the count drops for a frame and grows back */
    }
    t3_renderer_render(r, s, cam);
    t3_renderer_wgpu_submit(r);
    if (!t3_renderer_wgpu_read(r, px + (size_t)f * W * H * 4)) { fprintf(stderr, "read back failed\n"); return 1; }
  }
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  unsigned partial = t3_wgpu_irec_partial_writes();
  size_t bytes = (size_t)W * H * 4 * FRAMES;
  if (write) {
    FILE *fp = fopen(argv[2], "wb");
    if (!fp || fwrite(px, bytes, 1, fp) != 1) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fclose(fp);
    printf("reference: %u record(s) written in part\n", partial);
  } else {
    FILE *fp = fopen(argv[2], "rb");
    uint8_t *ref = malloc(bytes);
    if (!fp || fread(ref, bytes, 1, fp) != 1) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    fclose(fp);
    int bad = 0;
    for (int f = 0; f < FRAMES; f++) {
      int d = 0;
      for (size_t i = 0; i < (size_t)W * H * 4; i++) d += px[(size_t)f * W * H * 4 + i] != ref[(size_t)f * W * H * 4 + i];
      if (d) { printf("FAIL  frame %d: the picture differs from the whole-record reference (%d bytes)\n", f, d); bad++; }
    }
    fails += bad;
    printf("%u record(s) written in part, %d of %d frames differ\n", partial, bad, FRAMES);
    if (!partial) { printf("FAIL  no record was written in part\n"); fails++; }
    free(ref);
  }
  free(px);
  t3_release(a); t3_release(b); t3_release(c); t3_release(ground); t3_release(pg); t3_release(pm); t3_release(box); t3_release(ball); t3_release(m1); t3_release(m2);
  t3_release(amb); t3_release(sun); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_wgpu_irec_rows: ok");
  return fails ? 1 : 0;
}
