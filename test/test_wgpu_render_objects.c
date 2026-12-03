/* WebGPU render objects (renderer_wgpu.inc): a draw whose inputs are what they were reuses its program and its plan
 * (pipeline, vertex and index buffers), and every change to an input is seen at the next draw. Twenty frames, each after
 * a change a game makes between renders, most of them without a version bump where three.c reads the field itself:
 * a material's colour, roughness, transparency and opacity, side, its map set and the map's wrapping and repeat,
 * vertex colours turned on with a colour attribute set; a geometry's normals rewritten (version bumped) and its index
 * rewritten; an InstancedMesh's matrices moved, its count lowered and raised, instance colours added; a light added,
 * fog turned on, a mesh's receiveShadow turned off, a mesh freed and another made (at the same address, as often),
 * an extension material's hook values changed. Each frame is drawn after a render of its own in which one material
 * writes no colour. Lit MeshStandardMaterials casting PCF shadows, programs from a table of
 * the test's own (build/test/rotab).
 *   ./test_wgpu_render_objects --write <file>     (with T3_TEST_RO_OFF=1 T3_TEST_WGPU_MEMO_OFF=1: every draw chooses
 *                                                  and plans in full, and checks its geometry and instances in full)
 *   ./test_wgpu_render_objects --compare <file>   (also run with T3_TEST_RO_VERIFY=1: every reuse checked)
 * Every frame must be the same byte for byte, with no WebGPU error and nothing skipped. The control
 * (T3_TEST_RO_VERIFY=2 with --compare) leaves the material out of the signature and must fail.
 * Exits 0 on success, 1 on a failure, 77 when no WebGPU adapter is available. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"
#include "gen/programs.h"

extern const t3_gen_table rotab_gl, rotab_wgpu;

#define W 128
#define H 96
#define FRAMES 20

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
static float tint[3] = { 1, 0.8f, 0.6f };
static t3_texture *tint_map;
static void fill(t3_extension_ctx *c, void *user) {
  (void)user;
  float s = 1;
  t3_extension_set_uniform(c, "tint", tint, 3);
  t3_extension_set_uniform(c, "tintScale", &s, 1);
  t3_extension_set_texture(c, "tintMap", tint_map);
}
static int differ(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H * 4; i++) n += a[i] != b[i];
  return n;
}

int main(int argc, char **argv) {
  if (argc < 3 || (strcmp(argv[1], "--write") && strcmp(argv[1], "--compare"))) {
    fprintf(stderr, "usage: test_wgpu_render_objects --write|--compare <file>\n");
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
  t3_register_program_table(&rotab_gl, &rotab_wgpu);

  t3_scene *scene = t3_scene_new();
  scene->has_background = true;
  scene->background = t3_color_hex(0x203040);
  t3_camera *cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 100);
  t3_object_set_position(cam, 0, 5, 9);
  t3_object_look_at(cam, 0, 0, 0);
  t3_light *sun = t3_directional_light_new(0xffffff, 2.0f);
  t3_object_set_position(sun, 3, 6, 2);
  sun->base.cast_shadow = true;
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  uint8_t checker[8 * 8 * 4];
  for (int i = 0; i < 64; i++) {
    bool on = ((i % 8) / 2 + (i / 8) / 2) & 1;
    checker[i * 4] = on ? 230 : 40; checker[i * 4 + 1] = on ? 200 : 90; checker[i * 4 + 2] = on ? 120 : 220; checker[i * 4 + 3] = 255;
  }
  t3_texture *map = t3_data_texture_new(8, 8, checker);
  map->mag_filter = T3_LINEAR;
  tint_map = t3_data_texture_new(8, 8, checker);
  t3_material *mats[6];
  for (int i = 0; i < 6; i++) { mats[i] = t3_mesh_standard_material_new(0x4080c0 + (uint32_t)i * 0x302010); mats[i]->roughness = 0.4f + 0.1f * (float)i; }
  t3_material *ext = t3_mesh_standard_material_new(0xffffff);
  t3_material_set_extension(ext, "tint");
  t3_geometry *pg = t3_plane_geometry_new(14, 14, 1, 1);
  t3_mesh *plane = t3_mesh_new(pg, mats[5]);
  plane->base.receive_shadow = true;
  t3_object_set_rotation(plane, -1.5707964f, 0, 0);
  t3_object_add(&scene->base, plane);
  t3_geometry *box = t3_box_geometry_new(0.8f, 0.8f, 0.8f, 1, 1, 1);
  t3_geometry *geos[5];
  t3_mesh *meshes[6];
  for (int i = 0; i < 5; i++) {
    geos[i] = t3_sphere_geometry_new(0.45f, 10 + i, 8);
    meshes[i] = t3_mesh_new(geos[i], mats[i]);
    meshes[i]->base.cast_shadow = meshes[i]->base.receive_shadow = true;
    t3_object_set_position(meshes[i], -3.6f + 1.8f * (float)i, 0.6f, 0);
    t3_object_add(&scene->base, meshes[i]);
  }
  meshes[5] = t3_mesh_new(box, ext);
  meshes[5]->base.cast_shadow = true;
  t3_object_set_position(meshes[5], 0, 0.5f, 2.2f);
  t3_object_add(&scene->base, meshes[5]);
  t3_instanced_mesh *ims[2];
  for (int k = 0; k < 2; k++) {
    ims[k] = t3_instanced_mesh_new(box, mats[k + 1], 3);
    for (int i = 0; i < 3; i++) {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = -2.0f + 1.4f * (float)i; m.e[13] = 0.45f; m.e[14] = -2.2f - 1.4f * (float)k;
      t3_instanced_mesh_set_matrix_at(ims[k], i, &m);
    }
    ims[k]->mesh.base.cast_shadow = ims[k]->mesh.base.receive_shadow = true;
    t3_object_add(&scene->base, ims[k]);
  }

  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  t3_renderer_set_extension(r, "tint", fill, NULL);
  static uint8_t px[FRAMES][W * H * 4], ref[FRAMES][W * H * 4];
  static const char *what[FRAMES] = {
    "drawn", "drawn again", "a material's colour and roughness", "a material made transparent at half opacity",
    "a material made double sided", "a map set on a material", "the map repeated", "a geometry's normals rewritten",
    "vertex colours on, a colour attribute set", "instances moved, the count lowered", "the count raised again",
    "instance colours added", "a point light added", "fog on", "a mesh's receiveShadow off", "a mesh freed, another made",
    "an index rewritten", "a transparent material made back sided", "an extension's values changed", "drawn again at the end",
  };
  unsigned skipped = 0;
  for (int f = 0; f < FRAMES; f++) {
    switch (f) {
    case 2: mats[0]->color = t3_color_hex(0xc04020); mats[0]->roughness = 0.9f; break;
    case 3: mats[1]->transparent = true; mats[1]->opacity = 0.5f; break;
    case 4: mats[2]->side = T3_DOUBLE_SIDE; break;
    case 5: t3_material_set_map(mats[3], map); break;
    case 6: map->wrap_s = map->wrap_t = T3_REPEAT; map->repeat = (t3_vec2){ 3, 2 }; break;
    case 7: {
      t3_attribute *n = geos[4]->attributes[T3_ATTR_NORMAL];
      for (int k = 0; k < n->count * 3; k++) ((float *)n->array)[k] = k % 3 == 2 ? 1.0f : 0.0f;
      n->version++;
      break;
    }
    case 8: {
      int n = geos[0]->attributes[T3_ATTR_POSITION]->count;
      float *c = malloc((size_t)n * 3 * sizeof *c);
      for (int k = 0; k < n * 3; k++) c[k] = (float)((k * 7) % 10) / 10.0f;
      t3_attribute *ca = t3_attribute_new(T3_FLOAT32, c, n, 3);
      free(c);
      t3_geometry_set_attribute(geos[0], T3_ATTR_COLOR, ca);
      t3_release(ca);
      mats[0]->vertex_colors = true;
      break;
    }
    case 9: {
      t3_mat4 m;
      t3_mat4_identity(&m);
      m.e[12] = 2.5f; m.e[13] = 1.2f; m.e[14] = -2.2f;
      t3_instanced_mesh_set_matrix_at(ims[0], 0, &m);
      ims[0]->count = 2;
      break;
    }
    case 10: ims[0]->count = 3; break;
    case 11: for (int i = 0; i < 3; i++) t3_instanced_mesh_set_color_at(ims[1], i, t3_color_hex(0x802040 + 0x206010 * (uint32_t)i)); break;
    case 12: {
      t3_light *pl = t3_point_light_new(0xffc080, 3, 0, 2);
      t3_object_set_position(pl, 0, 2, 1);
      t3_object_add(&scene->base, pl);
      t3_release(pl);
      break;
    }
    case 13: scene->fog = t3_fog_linear(0x203040, 4, 16); break;
    case 14: plane->base.receive_shadow = false; break;
    case 15: {
      t3_object_remove(&scene->base, meshes[3]);
      t3_release(meshes[3]);
      meshes[3] = t3_mesh_new(geos[3], mats[4]);
      t3_object_set_position(meshes[3], -3.6f + 1.8f * 3, 0.6f, 0.8f);
      meshes[3]->base.cast_shadow = true;
      t3_object_add(&scene->base, meshes[3]);
      break;
    }
    case 16: {
      t3_attribute *ix = geos[2]->index;
      for (int k = ix->count / 2; k < ix->count; k++) ((uint16_t *)ix->array)[k] = 0;
      ix->version++;
      break;
    }
    case 17: mats[1]->side = T3_BACK_SIDE; break;
    case 18: tint[0] = 0.3f; tint[2] = 1; break;
    default: break;
    }
    /* a render of the same scene before each frame's, with one material changed for it and restored after (a game's
     * depth or reflection pass): the next render must draw with the material as it is again */
    mats[4]->color_write = false; mats[4]->depth_write = f & 1;
    t3_renderer_render(r, scene, cam);
    t3_renderer_wgpu_submit(r);
    mats[4]->color_write = true; mats[4]->depth_write = true;
    t3_renderer_shadow_needs_update(r);
    t3_renderer_render(r, scene, cam);
    skipped += t3_renderer_info(r)->skipped;
    t3_renderer_wgpu_submit(r);
    t3_renderer_wgpu_read(r, px[f]);
  }
  int fails = 0;
  if (skipped) { printf("FAIL  %u draws skipped (%s)\n", skipped, t3_renderer_last_error(r) ? t3_renderer_last_error(r) : ""); fails++; }
  if (write) {
    FILE *f = fopen(argv[2], "wb");
    if (!f || fwrite(px, sizeof px, 1, f) != 1) { fprintf(stderr, "cannot write %s\n", argv[2]); return 1; }
    fclose(f);
    for (int k = 1; k < FRAMES - 1; k++)
      if (k != 1 && !differ(px[k], px[k - 1])) { printf("FAIL  %s changed nothing in the picture\n", what[k]); fails++; }
  } else {
    FILE *f = fopen(argv[2], "rb");
    if (!f || fread(ref, sizeof ref, 1, f) != 1) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    fclose(f);
    for (int k = 0; k < FRAMES; k++) {
      int d = differ(px[k], ref[k]);
      if (d) { printf("FAIL  frame %d, %s: the picture differs from the one drawn in full (%d bytes)\n", k, what[k], d); fails++; }
    }
  }
  if (errors) { printf("FAIL  %d WebGPU error(s)\n", errors); fails++; }
  t3_renderer_destroy(r);
  if (!fails) printf("test_wgpu_render_objects: %d frames the same as drawn in full, ok\n", FRAMES);
  return fails ? 1 : 0;
}
