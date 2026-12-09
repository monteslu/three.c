/* The scene update's world matrices with a parent's identity check made only by a child that recomputes (default)
 * against the check made for every parent first (T3_TEST_WORLD_IDENT=1, the reference): the same bits. A tree of
 * groups and meshes, some parents the identity (untransformed groups), some not, moved over several updates (an
 * object, a parent, a parent set back to the identity), prints one hash of every world matrix after each update;
 * test/run.sh compares the default's hashes with the reference's, and T3_TEST_WORLD_IDENT=2 (every parent taken as the
 * identity, a control) must print others.
 *
 *   ./build/test/test_world_ident > a.txt; T3_TEST_WORLD_IDENT=1 ./build/test/test_world_ident > b.txt; cmp a.txt b.txt */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "three.h"

static uint32_t hash, rng = 12345;
static float rnd(void) { rng = rng * 1664525u + 1013904223u; return (float)(rng >> 8) / 16777216.0f; }
static void fold(t3_object *o, void *u) {
  (void)u;
  const uint8_t *b = (const uint8_t *)o->matrix_world.e;
  for (size_t i = 0; i < sizeof o->matrix_world.e; i++) hash = (hash ^ b[i]) * 16777619u;
}

int main(void) {
  t3_scene *s = t3_scene_new();
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_object *objs[64];
  int n = 0;
  for (int a = 0; a < 4; a++) {
    t3_object *top = t3_group_new();
    if (a & 1) t3_object_set_position(top, rnd() * 10, rnd(), rnd() * 10); /* (the others stay the identity) */
    t3_object_add(&s->base, top);
    objs[n++] = top;
    for (int b = 0; b < 3; b++) {
      t3_object *mid = t3_group_new();
      if (b) t3_object_set_rotation(mid, rnd(), rnd() * 3, 0);
      t3_object_add(top, mid);
      objs[n++] = mid;
      for (int c = 0; c < 3; c++) {
        t3_mesh *me = t3_mesh_new(g, m);
        t3_object_set_position(me, rnd() * 4, rnd() * 4, rnd() * 4);
        t3_object_add(mid, me);
        objs[n++] = &me->base;
      }
    }
  }
  for (int frame = 0; frame < 6; frame++) {
    if (frame == 2) t3_object_set_position(objs[1], 3, 0, 0);   /* a parent that was the identity moves */
    if (frame == 3) t3_object_set_position(objs[5], 1, 2, 3);   /* another parent moves */
    if (frame == 4) t3_object_set_position(objs[1], 0, 0, 0);   /* the parent is the identity again */
    if (frame == 5) t3_object_set_rotation(objs[0], 0, 1, 0);   /* a top group turns */
    t3_object_update_matrix_world(s, false);
    hash = 2166136261u;
    t3_object_traverse(s, fold, NULL);
    printf("update %d: %08x\n", frame, hash);
  }
  return 0;
}
