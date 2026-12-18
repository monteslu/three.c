/* A second UV set moves a coat normal map half a texture to the right.
 * Switching channels must give the same highlight as shifting the map. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "three.h"
#define W 128
#define H 96
#include "frame_test.h"

static uint8_t pixels[4][W*H*4];

int main(void) {
  int st = setup();
  if (st) return st;
  t3_renderer *r = renderer();
  t3_scene *scene = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(50, (float)W / H, 0.1f, 50);
  t3_object_set_position(cam, 0, 0, 3);
  t3_light *sun = t3_directional_light_new(0xffffff, 3);
  t3_object_set_position(sun, 0, 0, 5);
  t3_object_add(&scene->base, sun);
  t3_release(sun);
  t3_geometry *g = t3_plane_geometry_new(3, 2, 1, 1);
  float coords[8];
  memcpy(coords, g->attributes[T3_ATTR_UV]->array, sizeof coords);
  for (int i = 0; i < 8; i += 2) coords[i] += 0.5f;
  t3_geometry_set_attribute(g, T3_ATTR_UV1, t3_attribute_new(T3_FLOAT32, coords, 4, 2));
  t3_material *m = t3_mesh_physical_material_new(0x181818);
  m->roughness = 1;
  m->clearcoat = 1;
  m->clearcoat_roughness = 0.28f;
  const uint8_t texels[] = { 128,128,255,255, 128,128,255,255, 232,128,200,255, 232,128,200,255 };
  t3_texture *map = t3_texture_new(4, 1, texels);
  map->generate_mipmaps = false;
  map->min_filter = T3_LINEAR;
  t3_material_set_texture(m, T3_CLEARCOAT_NORMAL_MAP, map);
  t3_mesh *mesh = t3_mesh_new(g, m);
  t3_object_add(&scene->base, mesh);
  t3_release(mesh); t3_release(m); t3_release(g);
  int failed = 0;
  for (int i = 0; i < 4; i++) {
    map->channel = i == 1;
    map->offset.x = i == 2 ? 0.5f : 0;
    t3_renderer_render(r, scene, cam);
#ifdef T3_WGPU
    t3_renderer_wgpu_submit(r);
#endif
    read_frame(r, pixels[i]);
    const char *missing = t3_renderer_generated_missing(r);
    if (t3_renderer_info(r)->skipped || (missing && *missing)) {
      fprintf(stderr, "incomplete frame %d: %s\n", i, missing ? missing : "");
      failed = 1;
    }
  }
  int changed = 0, mismatch = 0;
  for (int i = 0; i < W * H * 4; i += 4) {
    changed += abs((int)pixels[0][i] - pixels[1][i]) > 8;
    mismatch += abs((int)pixels[1][i] - pixels[2][i]) > 2;
  }
  fprintf(stderr, BACKEND " coat UV1: %d changed, %d mismatches\n", changed, mismatch);
  if (changed < 200 || mismatch > 8 || memcmp(pixels[0], pixels[3], sizeof pixels[0])) failed = 1;
#ifdef T3_WGPU
  if (wgpu_errors) failed = 1;
#endif
  t3_renderer_destroy(r);
  t3_release(map); t3_release(cam); t3_release(scene);
  return failed;
}
