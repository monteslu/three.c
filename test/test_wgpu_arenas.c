/* WebGPU: static geometry data shares arenas: each interleaved vertex set is appended to an arena of its stride and
 * drawn with baseVertex, each index attribute to an arena of its size and drawn from its firstIndex, so a pass binds
 * them once instead of a vertex and an index buffer for each geometry. Meshes of 24 different spheres (uint16
 * indices), a non-indexed copy of one, a sphere of 66049 vertices (uint32 indices), a mesh of two groups with two
 * materials, lit MeshStandardMaterials casting shadows on a plane:
 *   - drawn: the picture drawn with every vertex set and index in a buffer of its own (T3_TEST_WGPU_ARENAS_OFF=1, the
 *     --write run) byte for byte, in fewer pass sets;
 *   - one sphere's index rewritten (half its triangles dropped, version bumped): the same;
 *   - that index rewritten six times (still in the arena), then a dozen (it moves to a buffer of its own): the same;
 *   - one sphere's normals written without a version bump, then a sphere of 263169 vertices added (more than the vertex
 *     arena holds: it grows, its contents copied on the GPU, so the unbumped normals stay unseen as in their own
 *     buffer): the same.
 * No WebGPU error. With T3_TEST_ARENA_LIMIT=<bytes> (a device whose maxBufferSize is that) no arena buffer is larger
 * (the 263169-vertex sphere, past it, takes a buffer of its own) and the pictures are the same: a buffer past the
 * device's limit is a validation error that loses every command buffer drawing from it. Its control
 * (T3_TEST_ARENA_UNCAPPED=1, arenas grow as before) must fail.
 *   ./test_wgpu_arenas --write <file>     (with T3_TEST_WGPU_ARENAS_OFF=1)
 *   ./test_wgpu_arenas --compare <file>
 * The control (T3_TEST_CONTROL=1 with --compare) rewrites the index without bumping its version, so the sphere keeps
 * its old triangles and must fail against the reference picture.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 128
#define H 96
#define N 26

void t3__wgpu_counters(t3_renderer *r, unsigned out[3]);
uint64_t t3__wgpu_arena_peak(void);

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

int main(int argc, char **argv) {
  if (argc < 3 || (strcmp(argv[1], "--write") && strcmp(argv[1], "--compare"))) {
    fprintf(stderr, "usage: test_wgpu_arenas --write|--compare <file>\n");
    return 2;
  }
  bool write = !strcmp(argv[1], "--write"), control = getenv("T3_TEST_CONTROL") != NULL;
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

  scene = t3_scene_new();
  scene->has_background = true;
  scene->background = t3_color_hex(0x203040);
  cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 100);
  t3_object_set_position(cam, 0, 4, 9);
  t3_object_look_at(cam, 0, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x404050, 0.6f), *sun = t3_directional_light_new(0xffffff, 2.0f);
  t3_object_set_position(sun, 3, 6, 2);
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_release(amb); t3_release(sun);
  sun->base.cast_shadow = true;
  t3_material *mats[4];
  for (int i = 0; i < 4; i++) { mats[i] = t3_mesh_standard_material_new(0x4080c0 + i * 0x302010); mats[i]->roughness = 0.4f + 0.15f * i; }
  t3_geometry *pg = t3_plane_geometry_new(14, 14, 1, 1);
  t3_mesh *plane = t3_mesh_new(pg, mats[3]);
  plane->base.receive_shadow = true;
  t3_object_set_rotation(plane, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, plane);
  t3_release(plane); t3_release(pg);
  t3_geometry *geos[N];
  for (int i = 0; i < N; i++) {
    geos[i] = i == 24 ? t3_geometry_to_non_indexed(geos[0]) : i == 25 ? t3_sphere_geometry_new(0.5f, 256, 256)
            : t3_sphere_geometry_new(0.35f, 6 + i, 4 + i / 2);
    t3_mesh *m = t3_mesh_new(geos[i], mats[i & 3]);
    m->base.cast_shadow = true;
    t3_object_set_position(m, -4.5f + (i % 9), 0.5f + 0.2f * (i & 1), -2 + (i / 9) * 1.5f);
    t3_object_add(&scene->base, m);
    t3_release(m);
  }
  {
    t3_geometry *gg = t3_box_geometry_new(0.8f, 0.8f, 0.8f, 1, 1, 1);
    t3_material *two[2] = { mats[0], mats[2] };
    t3_mesh *mm = t3_mesh_new_multi(gg, two, 2);
    t3_object_set_position(mm, 3.5f, 0.5f, 2.5f);
    mm->base.cast_shadow = true;
    t3_object_add(&scene->base, mm);
    t3_release(mm); t3_release(gg);
  }

  static uint8_t px[5][W * H * 4], ref[5][W * H * 4];
  t3_renderer *r = renderer();
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  draw(r, px[0]);
  unsigned c0[3], c1[3];
  t3__wgpu_counters(r, c0);
  draw(r, px[0]);
  t3__wgpu_counters(r, c1);
  unsigned made = c1[1] - c0[1];   /* (the pass sets of one frame) */
  /* one sphere's index: half its triangles dropped */
  t3_attribute *ix = geos[3]->index;
  int nidx = ix->count;
  for (int k = nidx / 6 * 3; k < nidx; k++) ((uint16_t *)ix->array)[k] = 0;
  if (!(control && !write)) ix->version++;
  t3_renderer_shadow_needs_update(r);
  draw(r, px[1]);
  /* rewritten a dozen times */
  for (int t = 0; t < 12; t++) {
    for (int k = nidx / 6 * 3 + t * 3; k < nidx / 6 * 3 + t * 3 + 3 && t * 3 < nidx; k++) ((uint16_t *)ix->array)[k] = (uint16_t)(k % 50);
    ix->version++;
    t3_renderer_shadow_needs_update(r);
    draw(r, px[t < 6 ? 2 : 3]);
  }
  /* a sphere's normals written without a version bump (its buffer keeps the old ones), then a sphere of 263169
   * vertices added: the vertex arena grows, its contents copied, so the unbumped normals stay unseen */
  {
    t3_attribute *nrm = geos[5]->attributes[T3_ATTR_NORMAL];
    for (int k = 0; k < nrm->count * 3; k++) ((float *)nrm->array)[k] = k % 3 == 1 ? 1.0f : 0.0f;
  }
  t3_geometry *bigg = t3_sphere_geometry_new(0.6f, 512, 512);
  t3_mesh *big = t3_mesh_new(bigg, mats[1]);
  t3_object_set_position(big, 0, 2.5f, 2.5f);
  t3_object_add(&scene->base, big);
  draw(r, px[4]);
  int fails = 0;
  if (write) {
    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(&made, sizeof made, 1, f) != 1 || fwrite(px, sizeof px, 1, f) != 1) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fclose(f);
    printf("own buffers: %u pass sets in a frame\n", made);
  } else {
    FILE *f = fopen(argv[2], "rb");
    unsigned want = 0;
    if (!f || fread(&want, sizeof want, 1, f) != 1 || fread(ref, sizeof ref, 1, f) != 1) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    fclose(f);
    static const char *step[5] = { "drawn", "an index rewritten", "an index rewritten six times", "an index rewritten a dozen times", "the vertex arena grown" };
    printf("arenas: %u pass sets in a frame (own buffers: %u)\n", made, want);
    if (!(made < want)) { printf("FAIL  no fewer pass sets than with own buffers\n"); fails++; }
    for (int k = 0; k < 5; k++) {
      int d = differ(px[k], ref[k]);
      if (d) { printf("FAIL  %s: the picture differs from the own buffers' (%d bytes)\n", step[k], d); fails++; }
    }
  }
  if (!differ(px[0], px[1]) && !(control && !write)) { printf("FAIL  the index rewritten changed nothing\n"); fails++; }
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  const char *lim = getenv("T3_TEST_ARENA_LIMIT");
  if (lim && t3__wgpu_arena_peak() > (uint64_t)atoi(lim)) {
    printf("FAIL  an arena buffer of %llu bytes, past the device's limit of %s\n", (unsigned long long)t3__wgpu_arena_peak(), lim); fails++;
  }
  t3_renderer_destroy(r);
  for (int i = 0; i < N; i++) t3_release(geos[i]);
  for (int i = 0; i < 4; i++) t3_release(mats[i]);
  t3_release(big); t3_release(bigg); t3_release(cam); t3_release(scene);
  if (!fails) puts("test_wgpu_arenas: ok");
  return fails ? 1 : 0;
}
