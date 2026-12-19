/* WebGPU: triangle culling before rasterisation (t3_renderer_set_triangle_culling, gen_wgpu_cull.inc) draws the same
 * picture to the bit as every triangle drawn. Meshes of many triangles that test each rule and its edges: a sphere
 * partly off screen, a far dense sphere of sub-pixel triangles (no sample covered), a ground grid the camera stands on
 * (triangles behind the camera and through the near plane), a double-sided torus knot (nothing culled for facing), an
 * inside-out sphere (BackSide: front faces culled), a mirrored copy (negative scale: the pipeline's winding as is), a
 * non-indexed geometry, a 16-bit and a 32-bit index, a draw range and groups (two materials), a plane seen edge-on,
 * and a mesh far from the origin (large translations, the rounding margin). Six views each, single sampled into the
 * canvas and four times multisampled into a target, with and without the depth prepass inside the render; the
 * reference is the same render with culling off. Culled draws must be made (render info triangle_cull_draws).
 * T3_TEST_WGPU_COMPAT=1 runs it on a compatibility-mode device. The control (T3_TEST_TRICULL_WRONG=1: the compute culls the faces the pipeline keeps) must fail.
 * cc ... -DT3_WGPU -I include -I src -I <dawn>/include test/test_triangle_cull.c build/native-wgpu/libthree.a
 *   -L<dawn>/lib -lwebgpu_dawn -lEGL -lGLESv2 -lz -lm   (exit 77 without a WebGPU adapter) */
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webgpu/webgpu.h>

#include "three.h"

bool t3__triangle_cull_kept(t3_renderer *r, uint64_t *kept, uint64_t *tested, uint32_t tiles[2]);   /* (src/renderer_wgpu.inc) */

#define W 320
#define H 200

static int fails;
static void check(bool ok, const char *what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) fails++; }

static WGPUInstance inst;
static WGPUDevice dev;
static WGPUQueue queue;
static int wgpu_errors;
static void adapter_cb(WGPURequestAdapterStatus st, WGPUAdapter a, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUAdapter *)u1 = st == WGPURequestAdapterStatus_Success ? a : NULL; *(int *)u2 = 1;
}
static void device_cb(WGPURequestDeviceStatus st, WGPUDevice d, WGPUStringView m, void *u1, void *u2) {
  (void)m; *(WGPUDevice *)u1 = st == WGPURequestDeviceStatus_Success ? d : NULL; *(int *)u2 = 1;
}
static void error_cb(WGPUDevice const *d, WGPUErrorType t, WGPUStringView m, void *u1, void *u2) {
  (void)d; (void)u1; (void)u2;
  if (wgpu_errors++ < 8) fprintf(stderr, "webgpu error %d: %.*s\n", (int)t, (int)m.length, m.data);
}
static int setup(void) {
  inst = wgpuCreateInstance(NULL);
  WGPUAdapter ad = NULL; int done = 0;
  /* (T3_TEST_WGPU_COMPAT=1: a compatibility-mode device, as wasmcart gives carts: 128 invocations a workgroup, 4 storage
   * buffers a stage) */
  bool compat = getenv("T3_TEST_WGPU_COMPAT") && atoi(getenv("T3_TEST_WGPU_COMPAT"));
  WGPURequestAdapterOptions ao = { .powerPreference = WGPUPowerPreference_HighPerformance,
                                   .featureLevel = compat ? WGPUFeatureLevel_Compatibility : WGPUFeatureLevel_Core };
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

static t3_scene *scene;
static t3_camera *cam;
static t3_object *far_group;

static t3_mesh *add(t3_geometry *g, uint32_t color, t3_side side, float x, float y, float z) {
  t3_material *m = t3_mesh_standard_material_new(color);
  m->side = side;
  m->roughness = 0.6f;
  t3_mesh *mesh = t3_mesh_new(g, m);
  t3_object_set_position(mesh, x, y, z);
  t3_object_add(&scene->base, mesh);
  t3_release(mesh);
  return mesh;
}
/* a geometry with 16-bit indices (the sphere's own are 32-bit when it has more than 65,535 vertices) */
static t3_geometry *with_u16(t3_geometry *g) {
  if (!g->index || g->index->type == T3_UINT16) return g;
  int n = g->index->count;
  uint16_t *ix = malloc(sizeof *ix * (size_t)n);
  for (int i = 0; i < n; i++) ix[i] = (uint16_t)((const uint32_t *)g->index->array)[i];
  t3_attribute *a = t3_attribute_new(T3_UINT16, ix, n, 1);
  free(ix);
  t3_geometry_set_index(g, a);
  t3_release(a);
  return g;
}
static t3_geometry *with_u32(t3_geometry *g) {
  if (!g->index || g->index->type == T3_UINT32) return g;
  int n = g->index->count;
  uint32_t *ix = malloc(sizeof *ix * (size_t)n);
  for (int i = 0; i < n; i++) ix[i] = ((const uint16_t *)g->index->array)[i];
  t3_attribute *a = t3_attribute_new(T3_UINT32, ix, n, 1);
  free(ix);
  t3_geometry_set_index(g, a);
  t3_release(a);
  return g;
}

static void build(void) {
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(55, (float)W / H, 0.05f, 400);
  t3_light *sun = t3_directional_light_new(0xfff0e0, 2.0f);
  t3_object_set_position(sun, 3, 8, 2);
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_light *amb = t3_ambient_light_new(0x404050, 1);
  t3_object_add(&scene->base, amb);
  t3_release(amb);
  /* the ground grid the camera stands over (triangles behind it and through its near plane) */
  t3_mesh *ground = add(with_u32(t3_plane_geometry_new(120, 120, 90, 90)), 0x708090, T3_FRONT_SIDE, 0, 0, 0);
  t3_object_set_rotation(ground, -1.5707964f, 0, 0);
  /* a sphere partly off screen (16-bit indices), and its mirror (negative scale) */
  add(with_u16(t3_sphere_geometry_new(2.0f, 64, 48)), 0xc08040, T3_FRONT_SIDE, -3, 2, -6);
  t3_mesh *mir = add(with_u16(t3_sphere_geometry_new(1.5f, 64, 48)), 0x40c080, T3_FRONT_SIDE, 3, 1.5f, -7);
  t3_object_set_scale(mir, -1, 1, 1);
  /* far and dense: most triangles cover no sample */
  add(t3_sphere_geometry_new(1.0f, 160, 120), 0xe0e0f0, T3_FRONT_SIDE, 6, 4, -60);
  /* double-sided (nothing culled for facing), inside-out (BackSide) */
  add(t3_torus_knot_geometry_new(1.2f, 0.35f, 200, 24, 2, 3), 0x8040c0, T3_DOUBLE_SIDE, 0, 2.5f, -10);
  add(t3_sphere_geometry_new(3.0f, 64, 48), 0x4060e0, T3_BACK_SIDE, 7, 3, -14);
  /* not indexed */
  t3_geometry *ni = t3_geometry_to_non_indexed(t3_sphere_geometry_new(1.2f, 48, 32));
  add(ni, 0xe04040, T3_FRONT_SIDE, -6, 1.2f, -9);
  /* a draw range and groups: two materials over halves of one sphere */
  t3_geometry *gg = t3_sphere_geometry_new(1.4f, 64, 48);
  int ni2 = gg->index->count;
  t3_geometry_add_group(gg, 0, ni2 / 2 / 3 * 3, 0);
  t3_geometry_add_group(gg, ni2 / 2 / 3 * 3, ni2 - ni2 / 2 / 3 * 3, 1);
  t3_material *ms[2] = { t3_mesh_standard_material_new(0xe0c040), t3_mesh_standard_material_new(0x40e0e0) };
  t3_mesh *multi = t3_mesh_new_multi(gg, ms, 2);
  t3_object_set_position(multi, 1, 1.4f, -4);
  t3_object_add(&scene->base, multi);
  t3_release(multi);
  t3_geometry *dr = t3_sphere_geometry_new(1.0f, 64, 48);
  dr->draw_start = 3 * 1000; dr->draw_count = 3 * 4000;
  add(dr, 0xa0a020, T3_FRONT_SIDE, -1.5f, 3.5f, -5);
  /* two geometries of one index, their positions 300 apart at one version (a terrain's chunks share an index so): each
   * culled by its own tiles (the control T3_TEST_TILES_VERSION=1 gives the second the first's) */
  t3_geometry *s1 = t3_sphere_geometry_new(1.1f, 64, 48), *s2 = t3_geometry_new();
  t3_attribute *p1 = s1->attributes[T3_ATTR_POSITION], *p2 = t3_attribute_new(T3_FLOAT32, p1->array, p1->count, 3);
  for (int i = 0; i < p2->count; i++) t3_attribute_f32(p2)[i * 3] += 300;
  t3_geometry_set_attribute(s2, T3_ATTR_POSITION, p2);
  t3_geometry_set_attribute(s2, T3_ATTR_NORMAL, s1->attributes[T3_ATTR_NORMAL]);
  t3_geometry_set_index(s2, s1->index);
  t3_release(p2);
  add(s1, 0xd080d0, T3_FRONT_SIDE, 2.5f, 4.2f, -8);
  add(s2, 0x80d0d0, T3_FRONT_SIDE, -300 - 1.0f, 4.6f, -9);
  /* a plane the camera sees edge-on in its first view */
  t3_mesh *edge = add(t3_plane_geometry_new(4, 4, 64, 64), 0xffa0a0, T3_FRONT_SIDE, 0, 1.0f, -3);
  t3_object_set_rotation(edge, 0, 1.5707964f, 0);
  /* far from the origin: a group carries a second set of meshes 6 km away, the camera visits it */
  far_group = t3_object_new();
  t3_object_set_position(far_group, 6000, 0, -6000);
  t3_object_add(&scene->base, far_group);
  for (int k = 0; k < 6; k++) {
    t3_material *m = t3_mesh_standard_material_new(0x60a0e0 + (uint32_t)k * 0x101000);
    t3_mesh *mesh = t3_mesh_new(t3_sphere_geometry_new(0.8f + 0.2f * (float)k, 96, 64), m);
    t3_object_set_position(mesh, -4.0f + 1.8f * (float)k, 1.0f, -6.0f - (float)(k % 3));
    t3_object_add(far_group, mesh);
    t3_release(mesh);
  }
}

static const float views[6][6] = {
  { 0, 1.0f, 2.5f, 0, 1.0f, -3 },          /* the edge-on plane */
  { 0, 1.6f, 3.0f, 0, 1.5f, -8 },          /* down the scene */
  { -2, 0.3f, 1.0f, 4, 2.0f, -10 },        /* low over the ground grid */
  { 5, 6.0f, 4.0f, 0, 1.0f, -9 },          /* from above */
  { 7, 3.0f, -14.0f, 0, 1.0f, -4 },        /* inside the BackSide sphere */
  { 6000, 1.5f, -6000 + 2.0f, 6000, 1.0f, -6006 },   /* the far group */
};

static t3_render_target *rt;
static t3_scene *show;
static t3_camera *ortho;
/* the frame drawn, read back as RGBA: single sampled into the canvas, or 4x multisampled into rt and drawn over the
 * canvas (nearest) */
static uint64_t kept, tested;
static unsigned draw(t3_renderer *r, int samples, uint8_t *out) {
  unsigned culled = 0;
  if (samples > 1) {
    t3_renderer_set_render_target(r, rt);
    t3_renderer_render(r, scene, cam);
    culled = t3_renderer_info(r)->triangle_cull_draws;
    t3_renderer_set_render_target(r, NULL);
    t3_renderer_render(r, show, ortho);
  } else {
    t3_renderer_render(r, scene, cam);
    culled = t3_renderer_info(r)->triangle_cull_draws;
  }
  t3_renderer_wgpu_submit(r);
  if (culled && !t3__triangle_cull_kept(r, &kept, &tested, NULL)) kept = tested = 0;
  t3_renderer_wgpu_read(r, out);
  return culled;
}

/* A wall covers only the left half of one dense mesh. Its object bound
 * must survive. A hole in the old depth must keep the triangles behind it. */
static void partial_wall(t3_renderer *r, uint8_t *ref, uint8_t *got) {
  enum { X = 161, Y = 97 };
  static float z[X*Y];
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(60, (float)W/H, 0.1f, 100);
  t3_mesh *rear = t3_mesh_new(t3_plane_geometry_new(10, 6, 384, 36), t3_mesh_basic_material_new(0x44aa88));
  t3_mesh *wall = t3_mesh_new(t3_plane_geometry_new(5, 5, 1, 1), t3_mesh_basic_material_new(0xbb4400));
  t3_object_set_position(rear, 0, 0, -6);
  t3_object_set_position(wall, -2.5f, 0, -3);
  t3_object_add(&scene->base, rear);
  t3_object_add(&scene->base, wall);
  t3_renderer_set_prepass_layers(r, 0);
  t3_renderer_set_meshlet_occlusion(r, false);
  draw(r, 1, ref);
  uint64_t all = kept;
  t3_occlusion oc = { .camera = cam, .depth = z, .w = X, .h = Y, .margin = 0.01f, .dilate = 1 };
  t3_mat4_multiply(&oc.view_proj, &cam->projection_matrix, &cam->matrix_world_inverse);
  for (int i = 0; i < X*Y; i++) z[i] = i % X < X/2 ? 3 : 1e30f;
  t3_renderer_set_occlusion(r, &oc);
  draw(r, 1, got);
  check(all && kept == all && memcmp(ref, got, W*H*4) == 0, "whole mesh survives partial occlusion");
  t3_renderer_set_meshlet_occlusion(r, true);
  draw(r, 1, got);
  uint64_t partial = kept;
  printf("partial wall: %llu of %llu triangles kept\n", (unsigned long long)partial, (unsigned long long)all);
  check(t3_renderer_info(r)->meshlets_hiz > 0 && partial < all*9/10 && partial >= all/2 && !memcmp(ref,got,W*H*4), "Hi-Z skips hidden meshlets and preserves every pixel");
  /* A very near outlier far outside the covered meshlets must not
   * expand every projected test to the width of the screen. */
  z[X-1] = 0.1f;
  oc.sweep = 18;
  t3_renderer_set_occlusion(r, &oc);
  draw(r, 1, got);
  printf("local sweep: %llu of %llu triangles kept\n", (unsigned long long)kept, (unsigned long long)all);
  check(kept < all && kept >= all/2 && !memcmp(ref,got,W*H*4), "unrelated foreground depth preserves local rejection");
  z[X-1] = 1e30f;
  oc.sweep = 0;
  for (int y = 20; y < 70; y++) for (int x = 25; x < 57; x++) z[y*X+x] = 1e30f;
  t3_renderer_set_occlusion(r, &oc);
  draw(r, 1, got);
  check(kept > partial && kept <= all && !memcmp(ref,got,W*H*4), "a hole opens the matching depth tiles");
  oc.grow = 4;
  t3_renderer_set_occlusion(r, &oc);
  draw(r, 1, got);
  check(kept == all && !memcmp(ref,got,W*H*4), "growth keeps meshlets reaching through the wall");
  oc.grow = 0;
  oc.sweep = X*3;
  t3_renderer_set_occlusion(r, &oc);
  draw(r, 1, got);
  check(kept == all && !memcmp(ref,got,W*H*4), "camera sweep keeps exposed meshlets");
  oc.sweep = 0;
  oc.camera = ortho;
  t3_renderer_set_occlusion(r, &oc);
  draw(r, 1, got);
  check(!t3_renderer_info(r)->meshlets_hiz && kept == all && !memcmp(ref,got,W*H*4), "depth from another camera is ignored");
  t3_renderer_set_occlusion(r, NULL);
}

int main(void) {
  int st = setup();
  if (st == 77) { puts("test_triangle_cull: no WebGPU adapter, skipped"); return 77; }
  if (st) return st;
  build();
  t3_render_target_options o = t3_render_target_options_default();
  o.samples = 4;
  o.min_filter = o.mag_filter = T3_NEAREST;
  rt = t3_render_target_new(W, H, &o);
  show = t3_scene_new();
  t3_material *sm = t3_mesh_basic_material_new(0xffffff);
  t3_material_set_map(sm, rt->texture);
  t3_mesh *q = t3_mesh_new(t3_plane_geometry_new(2, 2, 1, 1), sm);
  t3_object_add(&show->base, q);
  ortho = t3_orthographic_camera_new(-1, 1, 1, -1, 0.1f, 10);
  t3_object_set_position(ortho, 0, 0, 5);
  t3_renderer *r = t3_renderer_new(W, H);
  t3_renderer_use_wgpu(r, dev, queue, WGPUTextureFormat_RGBA8Unorm);
  t3_renderer_set_clear_color(r, 0x101418, 1);
  static uint8_t ref[W * H * 4], got[W * H * 4];
  char what[200];
  bool meshlets = getenv("T3_TEST_MESHLETS") != NULL;
  t3_renderer_set_meshlet_culling(r, meshlets);
  unsigned clusters = 0;
  unsigned total = 0;
  for (int pp = 0; pp < 2; pp++) {
    t3_renderer_set_prepass_layers(r, pp ? 1u : 0u);
    for (int samples = 1; samples <= 4; samples += 3)
      for (int v = 0; v < 6; v++) {
        t3_object_set_position(cam, views[v][0], views[v][1], views[v][2]);
        t3_object_look_at(cam, views[v][3], views[v][4], views[v][5]);
        t3_renderer_set_triangle_culling(r, 0);
        draw(r, samples, ref);
        t3_renderer_set_triangle_culling(r, 1000);
        unsigned culled = draw(r, samples, got);
        total += culled;
        clusters += t3_renderer_info(r)->meshlets_tested;
        size_t diff = 0;
        for (size_t i = 0; i < sizeof ref; i += 4) diff += memcmp(ref + i, got + i, 4) != 0;
        size_t lit = 0;
        for (size_t i = 0; i < sizeof ref; i += 4) lit += ref[i] != ref[0] || ref[i + 1] != ref[1];
        snprintf(what, sizeof what, "view %d, %dx, prepass %s: the same picture (%zu pixels differ; %u culled draws, %llu of %llu triangles kept; %zu pixels lit)", v,
                 samples, pp ? "on" : "off", diff, culled, (unsigned long long)kept, (unsigned long long)tested, lit);
        /* (the far group's view: 6 km from the origin the rounding margin keeps nearly every triangle) */
        check(diff == 0 && culled > 0 && kept > 0 && (v == 5 || kept < tested) && lit > W * H / 20, what);
      }
  }
  check(meshlets ? clusters > 0 : clusters == 0, "variable meshlet path matches requested mode");
  check(total > 0, "draws made from culled lists");
  if (meshlets) partial_wall(r, ref, got);
  check(!wgpu_errors, "no WebGPU errors");
  t3_renderer_destroy(r);
  if (fails) return 1;
  puts("ok test_triangle_cull: the culled lists draw the picture every triangle draws, byte for byte");
  return 0;
}
