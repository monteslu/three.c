/* The world-matrix update over a flattened copy of the tree (src/core.c update_world_flat) gives every object the
 * world matrix and _world_version the recursive walk gives it, byte for byte, over 120 frames of a scene that changes:
 * 21,000 objects in groups three deep, objects moved, groups moved, children added, removed and reparented, an
 * embedder's world matrix set on a group, matrix_auto_update off with a hand-set matrix, a skeleton helper (an
 * override). Two identical scenes, one walked each way. It prints the time of a walk of the still scene each way.
 * Control (T3_TEST_CONTROL=1): the flat walk never forces children (a parent's move does not reach them) and must
 * differ. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "three.h"

extern int t3__world_walk;
extern uint32_t t3__world_flat_builds;

typedef struct { t3_scene *scene; t3_object **all; int n; } world;
static void *junk[64000];
static int n_junk;
static uint32_t rng = 12345;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }
static float rf(void) { return (float)(rnd() % 10000) / 10000.0f; }

static void build(world *w, uint32_t seed) {
  rng = seed;
  w->scene = t3_scene_new();
  w->all = calloc(32000, sizeof *w->all);
  w->n = 0;
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  for (int a = 0; a < 30; a++) {
    t3_object *ga = (t3_object *)t3_group_new();
    ga->position = t3_v3(rf() * 100, 0, rf() * 100);
    t3_object_add(&w->scene->base, ga);
    w->all[w->n++] = ga;
    for (int b = 0; b < 10; b++) {
      t3_object *gb = (t3_object *)t3_group_new();
      gb->position = t3_v3(rf() * 10, rf(), rf() * 10);
      if (b == 3) gb->matrix_auto_update = false, gb->matrix = (t3_mat4){ { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 3, 4, 1 } };
      t3_object_add(ga, gb);
      w->all[w->n++] = gb;
      for (int c = 0; c < 70; c++) {
        junk[n_junk++] = malloc(64 + rnd() % 4096); /* (scattered in memory, as a game's objects are among everything else it makes) */
        t3_mesh *me = t3_mesh_new(g, m);
        me->base.position = t3_v3(rf(), rf(), rf());
        me->base.scale = t3_v3(1 + rf(), 1, 1);
        t3_object_add(gb, me);
        w->all[w->n++] = &me->base;
      }
    }
  }
  t3_release(g);
  t3_release(m);
}

/* the same change to both scenes (by index: the scenes are built alike) */
static void change(world *w, int frame, uint32_t seed) {
  rng = seed + (uint32_t)frame * 7919u;
  for (int k = 0; k < 40; k++) {
    t3_object *o = w->all[rnd() % (uint32_t)w->n];
    o->position.x += rf() - 0.5f;
    if (k % 7 == 0) o->quaternion = t3_quat_from_euler((t3_euler){ rf(), rf(), rf(), T3_XYZ });
  }
  if (frame % 10 == 3) { /* a child moves to another group */
    t3_object *o = w->all[300 + rnd() % (uint32_t)(w->n - 300)];
    t3_object *to = w->all[1 + 71 * (rnd() % 290)];
    if (o->type == T3_MESH && to->type == T3_GROUP) t3_object_add(to, o);
  }
  if (frame % 15 == 5) { /* an embedder's world on a group */
    t3_object *o = w->all[1 + 71 * (rnd() % 290)];
    if (o->type == T3_GROUP) t3_object_set_matrix_world(o, &(t3_mat4){ { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, rf(), rf(), rf(), 1 } });
  }
  if (frame % 20 == 9) { /* a hand-set matrix on a group that does not compose */
    t3_object *o = w->all[4 + 71 * 3];
    if (!o->matrix_auto_update) { o->matrix.e[12] += 0.5f; o->matrix_world_needs_update = true; }
  }
  if (frame == 40) { /* an override: a skeleton helper */
    t3_object *bones[2] = { (t3_object *)t3_bone_new(), (t3_object *)t3_bone_new() };
    t3_object_add(bones[0], bones[1]);
    t3_object_add(w->all[0], bones[0]);
    t3_object *h = (t3_object *)t3_skeleton_helper_new(bones[0]);
    t3_object_add(w->all[0], h);
    t3_release(h);
    t3_release(bones[1]);
    t3_release(bones[0]);
  }
}

static int compare(world *a, world *b, int frame) {
  int bad = 0;
  for (int i = 0; i < a->n; i++)
    if (memcmp(&a->all[i]->matrix_world, &b->all[i]->matrix_world, sizeof(t3_mat4)) ||
        a->all[i]->_world_version != b->all[i]->_world_version) {
      if (!bad) fprintf(stderr, "frame %d: object %d differs (versions %u / %u)\n", frame, i, a->all[i]->_world_version, b->all[i]->_world_version);
      bad++;
    }
  return bad;
}

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int main(void) {
  bool control = getenv("T3_TEST_CONTROL") != NULL;
  world flat, tree;
  build(&flat, 7), build(&tree, 7);
  int bad = 0;
  for (int f = 0; f < 120 && !bad; f++) {
    change(&flat, f, 99), change(&tree, f, 99);
    t3__world_walk = control ? 2 : 0;
    t3_object_update_matrix_world(flat.scene, false);
    t3__world_walk = 1;
    t3_object_update_matrix_world(tree.scene, false);
    bad = compare(&flat, &tree, f);
  }
  /* the still scene's walk, each way */
  double tf = 0, tt = 0;
  for (int r = 0; r < 200; r++) {
    t3__world_walk = 0;
    double t0 = now_ms();
    t3_object_update_matrix_world(flat.scene, false);
    tf += now_ms() - t0;
    t3__world_walk = 1;
    t0 = now_ms();
    t3_object_update_matrix_world(tree.scene, false);
    tt += now_ms() - t0;
  }
  printf("world walk of %d objects: flat %.3f ms, tree %.3f ms (flat copies made: %u)\n", flat.n, tf / 200, tt / 200, t3__world_flat_builds);
  for (int i = 0; i < n_junk; i++) free(junk[i]);
  if (bad) { printf("FAIL test_world_flat: %d object(s) differ from the tree walk\n", bad); return 1; }
  printf("ok test_world_flat\n");
  return 0;
}
