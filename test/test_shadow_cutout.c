/* A sphere and two instances sit outside the view. Only their shadows
 * reach the floor. Reuse the same objects while switching texture masks
 * and thresholds so stale material and caster caches are visible. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "three.h"
#define W 128
#define H 64
#include "frame_test.h"

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; fprintf(stderr, "FAIL (" BACKEND "): "); fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); } } while (0)

static t3_scene *scene;
static t3_camera *cam;
static t3_material *bm;
static void build(void) {
  scene = t3_scene_new();
  cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, -1, 5, 0.01f);
  t3_object_look_at(cam, -1, 0, 0);
  t3_light *amb = t3_ambient_light_new(0x404040, 1), *sun = t3_directional_light_new(0xffffff, 1.5f);
  t3_object_set_position(sun, 8, 6, 0);
  sun->base.cast_shadow = true;
  sun->shadow->map_width = sun->shadow->map_height = 512;
  t3_object_add(&scene->base, amb); t3_object_add(&scene->base, sun);
  t3_release(amb); t3_release(sun);
  t3_geometry *fg = t3_plane_geometry_new(12, 12, 1, 1), *sg = t3_sphere_geometry_new(0.8f, 32, 16);
  t3_material *fm = t3_mesh_standard_material_new(0xc0c0c0);
  bm = t3_mesh_standard_material_new(0xe08040);

  t3_mesh *floor = t3_mesh_new(fg, fm);
  t3_object_set_rotation(floor, -3.141592653589793f / 2, 0, 0);
  floor->base.receive_shadow = true;
  t3_mesh *ball = t3_mesh_new(sg, bm);
  t3_object_set_position(ball, 3, 3, 0);
  ball->base.cast_shadow = true;
  t3_instanced_mesh *im = t3_instanced_mesh_new(sg, bm, 2);
  for (int i = 0; i < 2; i++) {
    t3_mat4 m;
    t3_mat4_identity(&m);
    m.e[12] = 4.5f; m.e[13] = 3; m.e[14] = -1 + 2 * i;
    t3_instanced_mesh_set_matrix_at(im, i, &m);
  }
  im->mesh.base.cast_shadow = true;
  t3_object_add(&scene->base, floor); t3_object_add(&scene->base, ball); t3_object_add(&scene->base, im);
  t3_release(floor); t3_release(ball); t3_release(im); t3_release(fg); t3_release(sg); t3_release(fm);
}

static int different(const uint8_t *a, const uint8_t *b) {
  int n = 0;
  for (int i = 0; i < W * H; i++) if (abs(a[4*i] - b[4*i]) > 2) n++;
  return n;
}
static void render(t3_renderer *r, uint8_t *px) {
  t3_renderer_shadow_needs_update(r);
  t3_renderer_render(r, scene, cam);
#ifdef T3_WGPU
  t3_renderer_wgpu_submit(r);
#endif
  read_frame(r, px);
  const char *missing = t3_renderer_generated_missing(r);
  CHECK(!t3_renderer_info(r)->skipped && (!missing || !*missing), "incomplete render: %s", missing ? missing : "");
}
int main(void) {
  int st = setup();
  if (st) return st;
  build();
  t3_renderer *r = renderer();
  t3_renderer_set_shadow_map(r, true, T3_PCF_SHADOW_MAP);
  static uint8_t solid[W*H*4], clear[W*H*4], image[W*H*4];
  render(r, solid);
  bm->visible = false;
  render(r, clear);
  bm->visible = true;
  int area = different(solid, clear);
  CHECK(area > 1000, "control shadow covers only %d pixels", area);
  const uint8_t texels[] = { 64,255,64,128, 224,0,224,255 };
  t3_texture *map = t3_texture_new(2, 1, texels);
  map->generate_mipmaps = false;
  map->min_filter = T3_LINEAR;
  for (int mask = 1; mask <= 3; mask++) {
    t3_material_set_map(bm, mask & 1 ? map : NULL);
    t3_material_set_texture(bm, T3_ALPHA_MAP, mask & 2 ? map : NULL);
    bm->alpha_test = 0.65f;
    render(r, image);
    int change = different(solid, image), remaining = different(clear, image);
    printf(BACKEND " mask %d: %d pixels changed, %d still shadowed of %d\n", mask, change, remaining, area);
    CHECK(change > 100 && remaining > 100, "expected a partial shadow for mask %d", mask);
    map->offset.x = -1;
    render(r, image);
    CHECK(!different(clear, image), "low texel casts for mask %d", mask);
    bm->alpha_test = mask == 3 ? 0.18f : 0.1f;
    render(r, image);
    CHECK(!different(mask == 3 ? clear : solid, image), "threshold or product wrong for mask %d", mask);
    map->offset.x = 0;
    bm->alpha_test = 0;
    render(r, image);
    CHECK(!different(solid, image), "opaque caster did not return for mask %d", mask);
  }
  /* The casters are outside the camera. Only the shadow changes here. */
  t3_material_set_map(bm, NULL);
  t3_material_set_texture(bm, T3_ALPHA_MAP, NULL);
  bm->shadow_dither = true;
  static uint8_t repeat[W*H*4];
  double prev = -1;
  for (int level = 0; level <= 4; level++) {
    bm->opacity = level * 0.25f;
    render(r, image);
    render(r, repeat);
    CHECK(!memcmp(image, repeat, sizeof repeat), "coverage changed across identical frames");
    int loss = 0, total = 0;
    for (int i = 0; i < W*H*4; i += 4) {
      loss += clear[i] - image[i];
      total += clear[i] - solid[i];
    }
    double ratio = (double)loss / total;
    printf(BACKEND " opacity %.2f shadow loss %.3f\n", bm->opacity, ratio);
    CHECK(ratio > prev + 0.08, "opacity failed to increase coverage");
    if (level == 0 || level == 4) CHECK(!different(level ? solid : clear, image), "wrong endpoint");
    prev = ratio;
  }
  map->offset.x = -1;
  for (int mask = 1; mask <= 3; mask++) {
    t3_material_set_map(bm, mask & 1 ? map : NULL);
    t3_material_set_texture(bm, T3_ALPHA_MAP, mask & 2 ? map : NULL);
    bm->alpha_test = 0.18f;
    render(r, image);
    CHECK(!different(clear, image) == (mask == 3), "wrong fractional map product %d", mask);
    bm->alpha_test = 0;
    render(r, image);
    CHECK(different(clear, image) && different(solid, image), "missing fractional mask %d", mask);
  }
  bm->shadow_dither = false;
  bm->opacity = 0;
  render(r, image);
  CHECK(!different(solid, image), "disabling coverage must restore the solid caster");
#ifdef T3_WGPU
  CHECK(!wgpu_errors, "%d WebGPU errors", wgpu_errors);
#endif
  t3_renderer_destroy(r);
  t3_release(map); t3_release(bm); t3_release(cam); t3_release(scene);
  return failures ? 1 : 0;
}
