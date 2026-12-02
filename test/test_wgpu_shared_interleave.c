/* WebGPU: geometries made of the same attribute objects share one interleaved vertex buffer (r187 binds the
 * attributes' own buffers, so geometries sharing attributes share buffers there too). 40 InstancedMeshes, each with a
 * geometry of its own holding one shape's position, normal and uv attributes and index (and an instanced attribute of
 * its own, read by name, as a game gives each mesh its own per-instance data), a lit MeshLambertMaterial:
 *   - drawn, the meshes make one interleaved buffer between them (not one each), and the picture is the one drawn with
 *     every attribute in its own buffer (T3_TEST_WGPU_SEPARATE=1, the --write run) byte for byte;
 *   - the shared normals rewritten (version bumped): every mesh draws the new normals;
 *   - half the meshes freed: the rest still draw;
 *   each the separate buffers' picture byte for byte.
 * No WebGPU error.
 *   ./test_wgpu_shared_interleave --write <file>     (with T3_TEST_WGPU_SEPARATE=1)
 *   ./test_wgpu_shared_interleave --compare <file>
 * The control (T3_TEST_CONTROL=1 with --compare) rewrites the normals without bumping their version (an upload the
 * renderer cannot see), so the meshes keep the old normals and must fail against the separate buffers' picture.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

#define W 128
#define H 96
#define N 40

unsigned t3__wgpu_vertex_buffer_creates(t3_renderer *r);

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
    fprintf(stderr, "usage: test_wgpu_shared_interleave --write|--compare <file>\n");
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
  t3_geometry *shape = t3_sphere_geometry_new(0.3f, 16, 12);
  t3_material *mat = t3_mesh_lambert_material_new(0xd0a060);
  t3_instanced_mesh *mesh[N];
  for (int i = 0; i < N; i++) {
    t3_geometry *g = t3_geometry_new();
    for (int a = 0; a < T3_ATTR_COUNT; a++) if (shape->attributes[a]) t3_geometry_set_attribute(g, (t3_attr_slot)a, shape->attributes[a]);
    t3_geometry_set_index(g, shape->index);
    float own[2 * 4] = { (float)i };
    t3_attribute *ia = t3_instanced_buffer_attribute_new(T3_FLOAT32, own, 2, 4);
    t3_geometry_set_named_attribute(g, "aOwn", ia);
    t3_release(ia);
    mesh[i] = t3_instanced_mesh_new(g, mat, 2);
    t3_release(g);
    for (int k = 0; k < 2; k++) {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = -4.5f + (i % 10); m.e[13] = 0.8f * k; m.e[14] = -2 + (i / 10) * 1.2f;
      t3_instanced_mesh_set_matrix_at(mesh[i], k, &m);
    }
    t3_object_add(&scene->base, mesh[i]);
  }

  static uint8_t px[3][W * H * 4], ref[3][W * H * 4];
  t3_renderer *r = renderer();
  unsigned c0 = t3__wgpu_vertex_buffer_creates(r);
  draw(r, px[0]);
  unsigned made = t3__wgpu_vertex_buffer_creates(r) - c0;
  /* the shared normals rewritten, every one pointing up */
  t3_attribute *nrm = shape->attributes[T3_ATTR_NORMAL];
  float *nn = nrm->array;
  for (int v = 0; v < nrm->count; v++) { nn[v * 3] = 0; nn[v * 3 + 1] = 1; nn[v * 3 + 2] = 0; }
  if (!(control && !write)) nrm->version++;
  draw(r, px[1]);
  /* half the meshes freed */
  for (int i = 0; i < N; i += 2) { t3_object_remove(&scene->base, mesh[i]); t3_release(mesh[i]); mesh[i] = NULL; }
  draw(r, px[2]);
  int fails = 0;
  if (write) {
    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(px, sizeof px, 1, f) != 1) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fclose(f);
    printf("separate buffers: %u vertex and index buffers made\n", made);
  } else {
    FILE *f = fopen(argv[2], "rb");
    if (!f || fread(ref, sizeof ref, 1, f) != 1) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    fclose(f);
    static const char *step[3] = { "drawn", "the normals rewritten", "half the meshes freed" };
    printf("interleaved: %u vertex and index buffers made for %d meshes\n", made, N);
    for (int k = 0; k < 3; k++) {
      int d = differ(px[k], ref[k]);
      if (d) { printf("FAIL  %s: the picture differs from the separate buffers' (%d bytes)\n", step[k], d); fails++; }
    }
    /* each mesh: its instance matrices; the shape: one interleaved buffer and its index */
    if (made > N + 4) { printf("FAIL  %u buffers made: the meshes do not share the interleaved buffer\n", made); fails++; }
  }
  if (!differ(px[0], px[1]) && !(control && !write)) { printf("FAIL  the normals rewritten changed nothing\n"); fails++; }
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  t3_renderer_destroy(r);
  for (int i = 0; i < N; i++) if (mesh[i]) t3_release(mesh[i]);
  t3_release(shape); t3_release(mat); t3_release(cam); t3_release(scene);
  if (!fails) puts("test_wgpu_shared_interleave: ok");
  return fails ? 1 : 0;
}
