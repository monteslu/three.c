#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "three.h"

static void expect(t3_lod *l, t3_camera *c, float height, int level) {
  t3_object_update_matrix_world(c, true);
  t3_object_update_matrix_world(l, true);
  t3_lod_update_view(l, c, height);
  assert(l->current_level == level && l->error_px <= l->budget_px);
  for (int i = 0; i < l->level_count; i++) assert(l->levels[i].object->visible == (i == level));
}

int main(void) {
  t3_lod *l = t3_lod_new();
  t3_camera *p = t3_perspective_camera_new(90, 1, 0.1f, 200);
  t3_camera *o = t3_orthographic_camera_new(-5, 5, 5, -5, 0.1f, 200);
  for (int i = 0; i < 3; i++) {
    t3_object *child = t3_group_new();
    t3_lod_add_level(l, child, 50.f*i);
    t3_release(child);
  }
  t3_object_set_position(l, 0, 0, -10);
  expect(l, p, 1000, 0);
  t3_sphere bounds = { {0,0,0}, 1 };
  float errors[] = {0, 0.01f, 0.025f};
  assert(t3_lod_set_errors(l,bounds,errors,3,1));
  errors[1] = NAN;
  assert(!t3_lod_set_errors(l,bounds,errors,3,1));
  assert(!t3_lod_set_errors(l,bounds,errors,2,1));
  assert(!t3_lod_set_errors(l,bounds,(float[]){0,1,0.5f},3,1));
  expect(l,p,1000,1);
  assert(fabsf(l->error_px - 55.f/81) < 1e-5f);
  expect(l,p,500,2);
  expect(l,p,2000,0);
  p->zoom = 2;
  t3_camera_update_projection_matrix(p);
  expect(l,p,1000,0);
  p->zoom = 1;
  t3_camera_update_projection_matrix(p);
  t3_object_set_scale(l,2,1,1);
  expect(l,p,1000,0);
  t3_object_set_scale(l,1,1,1);
  t3_object_set_position(l,10,0,-10);
  expect(l,p,1100,0);
  t3_object_set_position(l,0,0,-10);
  expect(l,p,1100,1);
  t3_object_set_position(l,0,0,-0.8f);
  expect(l,p,1,0);
  expect(l,o,900,1);
  t3_object_set_position(l,0,0,-120);
  expect(l,o,900,1);
  expect(l,o,300,2);
  assert(t3_lod_set_errors(l,bounds,NULL,0,0));
  expect(l,o,900,2);
  t3_release(l); t3_release(o); t3_release(p);
  puts("ok screen error: zoom, viewport, scale, silhouette, near eye, ortho and legacy distance");
}
