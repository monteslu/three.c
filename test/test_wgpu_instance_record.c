/* WebGPU: an InstancedMesh's instance inputs (its matrices, its instance colours and its geometry's per-instance
 * attributes) are one instance record, each instance's values side by side, in an arena of records drawn with
 * firstInstance, instead of a buffer each.
 * 30 InstancedMeshes of three instances, each with instance colours and an instanced attribute of its own on its
 * geometry (carried, not read by the program), a lit MeshStandardMaterial, casting shadows on a plane:
 *   - drawn: the picture drawn with every input in its own buffer (T3_TEST_WGPU_SEPARATE=1, the --write run) byte for
 *     byte, in fewer pass sets;
 *   - instance matrices and colours changed (versions bumped) and a count lowered, and a matrix written without a
 *     version bump beside a colour bumped on one mesh (the record keeps the matrix its buffer would): the same;
 *   - a third of the meshes freed: the same;
 *   - one mesh's matrices changed and drawn a dozen times (its record moves to a buffer of its own): the same;
 *   - a mesh of 6000 instances added (the record arena is replaced, every record made again): the same.
 * No WebGPU error.
 *   ./test_wgpu_instance_record --write <file>     (with T3_TEST_WGPU_SEPARATE=1)
 *   ./test_wgpu_instance_record --compare <file>
 * The control (T3_TEST_CONTROL=1 with --compare) changes the matrices without bumping their version (an upload the
 * renderer cannot see), so the meshes keep the old matrices and must fail against the separate buffers' picture.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"
#include "gen_wgpu.h"

#define W 128
#define H 96
#define N 30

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
    fprintf(stderr, "usage: test_wgpu_instance_record --write|--compare <file>\n");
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
  t3_geometry *shape = t3_box_geometry_new(0.4f, 0.4f, 0.4f, 1, 1, 1);
  t3_material *mat = t3_mesh_standard_material_new(0xffffff);
  t3_geometry *pg = t3_plane_geometry_new(14, 14, 1, 1);
  t3_material *pm = t3_mesh_standard_material_new(0x909090);
  t3_mesh *plane = t3_mesh_new(pg, pm);
  plane->base.receive_shadow = true;
  t3_object_set_rotation(plane, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, plane);
  t3_release(plane); t3_release(pg); t3_release(pm);
  t3_instanced_mesh *mesh[N];
  for (int i = 0; i < N; i++) {
    t3_geometry *g = t3_geometry_new();
    for (int a = 0; a < T3_ATTR_COUNT; a++) if (shape->attributes[a]) t3_geometry_set_attribute(g, (t3_attr_slot)a, shape->attributes[a]);
    t3_geometry_set_index(g, shape->index);
    float own[3 * 2] = { (float)i, 1, 2, 3, 4, 5 };
    t3_attribute *ia = t3_instanced_buffer_attribute_new(T3_FLOAT32, own, 3, 2);
    t3_geometry_set_named_attribute(g, "aOwn", ia);
    t3_release(ia);
    mesh[i] = t3_instanced_mesh_new(g, mat, 3);
    t3_release(g);
    mesh[i]->mesh.base.cast_shadow = true;
    for (int k = 0; k < 3; k++) {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = -4.5f + (i % 10); m.e[13] = 0.3f + 0.6f * k; m.e[14] = -2 + (i / 10) * 1.5f;
      t3_instanced_mesh_set_matrix_at(mesh[i], k, &m);
      t3_instanced_mesh_set_color_at(mesh[i], k, t3_color_hex((unsigned)(0x4080c0 + i * 0x070301 + k * 0x300000) & 0xffffff));
    }
    t3_object_add(&scene->base, mesh[i]);
  }

  static uint8_t px[6][W * H * 4], ref[6][W * H * 4];
  t3_renderer *r = renderer();
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  draw(r, px[0]);
  unsigned c0[3], c1[3];
  t3__wgpu_counters(r, c0);
  draw(r, px[0]);
  t3__wgpu_counters(r, c1);
  unsigned made = c1[1] - c0[1];   /* (the pass sets of one frame) */
  /* matrices and colours changed, a count lowered */
  for (int i = 0; i < N; i += 2) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = -4.5f + (i % 10) + 0.3f; m.e[13] = 2.2f; m.e[14] = -2 + (i / 10) * 1.5f;
    t3_instanced_mesh_set_matrix_at(mesh[i], 1, &m);
    if (!(control && !write)) mesh[i]->instance_matrix->version++;
    t3_instanced_mesh_set_color_at(mesh[i + 1], 0, t3_color_hex(0xff2020));
    mesh[i + 1]->instance_color->version++;
  }
  mesh[3]->count = 2;
  /* a matrix written without a version bump beside a colour bumped on the same mesh: the matrix reaches the GPU no
   * sooner than its own buffer would take it (not with the colour) */
  {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = 0.5f; m.e[13] = 3.0f; m.e[14] = 0;
    t3_instanced_mesh_set_matrix_at(mesh[5], 2, &m);
    t3_instanced_mesh_set_color_at(mesh[5], 0, t3_color_hex(0x20ff20));
    mesh[5]->instance_color->version++;
  }
  draw(r, px[1]);
  /* a third freed */
  for (int i = 0; i < N; i += 3) { t3_object_remove(&scene->base, mesh[i]); t3_release(mesh[i]); mesh[i] = NULL; }
  draw(r, px[2]);
  /* one mesh's matrices changed and drawn a dozen times (its record moves to a buffer of its own) */
  for (int t = 0; t < 12; t++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = -4.5f + 1 + 0.05f * t; m.e[13] = 0.3f; m.e[14] = -2;
    t3_instanced_mesh_set_matrix_at(mesh[1], 0, &m);
    mesh[1]->instance_matrix->version++;
    draw(r, px[3]);
  }
  /* a mesh of 6000 instances added (more than the record arena holds: it is replaced and every record made again) */
  t3_instanced_mesh *big = t3_instanced_mesh_new(shape, mat, 6000);
  for (int k = 0; k < 6000; k++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[0] = m.e[5] = m.e[10] = 0.2f;
    m.e[12] = -5 + 0.1f * (k % 100); m.e[13] = 3.0f + 0.02f * (k / 100); m.e[14] = 2.5f;
    t3_instanced_mesh_set_matrix_at(big, k, &m);
    t3_instanced_mesh_set_color_at(big, k, t3_color_hex((unsigned)(k * 0x010203) & 0xffffff));
  }
  t3_object_add(&scene->base, big);
  draw(r, px[4]);
  /* Three parts use the same transform buffer in the same frame. One is
   * uncoloured, two have different colours. All three must stay distinct. */
  t3_instanced_mesh *parts[3];
  for (int i = 0; i < 3; i++) {
    parts[i] = t3_instanced_mesh_new(shape, mat, 3);
    if (i) {
      t3_release(parts[i]->instance_matrix);
      parts[i]->instance_matrix = t3_retain(parts[0]->instance_matrix);
    } else {
      for (int k = 0; k < 3; k++) {
        t3_mat4 m;
        t3_mat4_identity(&m);
        m.e[13] = 0.3f + k * 0.55f;
        t3_instanced_mesh_set_matrix_at(parts[0], k, &m);
      }
    }
    t3_object_set_position(parts[i], 0.7f * (i - 1), 0, 1.4f);
    for (int k = 0; k < 3; k++)
      if (i) t3_instanced_mesh_set_color_at(parts[i], k, t3_color_hex(i == 1 ? 0xff5020 : 0x20c080));
    t3_object_add(&scene->base, parts[i]);
  }
  int fails = 0;
  if (!write) {
    /* Check the record itself so draw sorting cannot hide a bad memo hit. */
    t3_wgpu *w = t3_wgpu_new(dev, queue, WGPUTextureFormat_RGBA8Unorm);
    t3_wgpu_irec record, saved[3];
    for (int i = 0; i < 3; i++) {
      if (!t3_wgpu_instance_record(w, parts[i], shape, &saved[i]) || saved[i].off_color != (i ? 16 : 255)) {
        printf("FAIL  shared matrices: part %d got the wrong colour layout\n", i);
        fails++;
      }
    }
    for (int i = 0; !fails && i < 3; i++) {
      if (!t3_wgpu_instance_record(w, parts[i], shape, &record) || record.base != saved[i].base ||
          record.buf != saved[i].buf || (saved[1].buf == saved[2].buf && saved[1].base == saved[2].base)) {
        printf("FAIL  shared matrices: part %d lost its own record\n", i);
        fails++;
      }
    }
    t3_wgpu_destroy(w);
  }
  draw(r, px[5]);
  for (int i = 0; i < 3; i++) t3_release(parts[i]);
  if (write) {
    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(&made, sizeof made, 1, f) != 1 || fwrite(px, sizeof px, 1, f) != 1) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fclose(f);
    printf("separate buffers: %u pass sets in a frame\n", made);
  } else {
    FILE *f = fopen(argv[2], "rb");
    unsigned want = 0;
    if (!f || fread(&want, sizeof want, 1, f) != 1 || fread(ref, sizeof ref, 1, f) != 1) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    fclose(f);
    static const char *step[6] = { "drawn", "matrices and colours changed", "a third freed", "one mesh changed a dozen times",
                                   "a mesh of 6000 instances added", "shared matrices with different colours" };
    printf("instance records: %u pass sets in a frame (separate buffers: %u)\n", made, want);
    if (!(made < want)) { printf("FAIL  no fewer pass sets than with separate buffers\n"); fails++; }
    for (int k = 0; k < 6; k++) {
      int d = differ(px[k], ref[k]);
      if (d) { printf("FAIL  %s: the picture differs from the separate buffers' (%d bytes)\n", step[k], d); fails++; }
    }
  }
  if (!differ(px[0], px[1]) && !(control && !write)) { printf("FAIL  the changes changed nothing\n"); fails++; }
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  t3_renderer_destroy(r);
  for (int i = 0; i < N; i++) if (mesh[i]) t3_release(mesh[i]);
  t3_release(big);
  t3_release(shape); t3_release(mat); t3_release(cam); t3_release(scene);
  if (!fails) puts("test_wgpu_instance_record: ok");
  return fails ? 1 : 0;
}
