/* t3_object_update_matrix_world over a large graph (the flattened walk a
 * graph that stays the same gets from its second update on) gives every
 * object the world matrix a plain recursive Object3D.updateMatrixWorld gives
 * it, bit for bit, frame after frame while objects move, switch
 * matrix_auto_update, set matrix_world from outside and while the graph
 * changes (adds, removes, an onUpdateMatrixWorld that changes the graph in the
 * middle of the walk, which also must run once per object per walk). It also
 * times the walk of a still graph of ~25,000 objects (printed; the walk's cost
 * per object). The control (T3_TEST_CONTROL=1) moves objects after the update
 * and must fail. No GL. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "three.h"

static int fails;
static void check(int ok, const char *what) {
  if (!ok && fails++ < 20) printf("test_world_walk: FAIL %s\n", what);
}

static uint32_t rng = 12345;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }
static float rf(void) { return (float)(rnd() % 2000) / 1000.0f - 1.0f; }

static const float ID[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

/* the reference: three.js's updateMatrixWorld(force) as written (every local
 * matrix composed from position, quaternion, scale when matrixAutoUpdate;
 * world = parent world * local, the parent's world passed through when it is
 * exactly the identity, as three.c does), into each object's user_data */
static float *ref_of(t3_object *o) {
  if (!o->user_data) o->user_data = calloc(16, sizeof(float));
  return o->user_data;
}
static void reference(t3_object *o, const float *pw) {
  float *w = ref_of(o);
  if (o->matrix_world_external) {
    memcpy(w, o->matrix_world.e, 64);
  } else {
    t3_mat4 l;
    if (o->matrix_auto_update) t3_mat4_compose(&l, o->position, o->quaternion, o->scale);
    else l = o->matrix;
    if (!pw || !memcmp(pw, ID, 64)) memcpy(w, l.e, 64);
    else { t3_mat4 p, r; memcpy(p.e, pw, 64); t3_mat4_multiply(&r, &p, &l); memcpy(w, r.e, 64); }
  }
  for (int i = 0; i < o->child_count; i++) reference(o->children[i], w);
}
static int compare(t3_object *o, int *n) {
  int bad = memcmp(o->matrix_world.e, ref_of(o), 64) != 0;
  (*n)++;
  for (int i = 0; i < o->child_count; i++) bad += compare(o->children[i], n);
  return bad;
}

/* every object of the graph, to pick from */
static t3_object **all; static int nall;
static void collect(t3_object *o) {
  all[nall++] = o;
  for (int i = 0; i < o->child_count; i++) collect(o->children[i]);
}

/* an onUpdateMatrixWorld that reshapes the graph once: moves its later
 * sibling under itself and adds a new object under its parent */
static int cb_calls, cb_reshape;
static t3_object *cb_extra;
static void reshape(t3_object *o) {
  cb_calls++;
  if (!cb_reshape) return;
  cb_reshape = 0;
  t3_object *p = o->parent;
  int me = 0;
  while (p->children[me] != o) me++;
  if (me + 1 < p->child_count) t3_object_add(o, p->children[me + 1]);
  cb_extra = t3_object_new();
  cb_extra->position = t3_v3(1, 2, 3);
  t3_object_add(p, cb_extra);
  t3_release(cb_extra);
}

int main(void) {
  int control = getenv("T3_TEST_CONTROL") != NULL;
  t3_scene *s = t3_scene_new();
  /* a city: 40 districts of 60 blocks of 10 objects, some groups moved off the identity */
  for (int d = 0; d < 40; d++) {
    t3_object *dist = t3_group_new();
    if (d % 3) dist->position = t3_v3(rf() * 100, 0, rf() * 100);
    t3_object_add(&s->base, dist);
    for (int b = 0; b < 60; b++) {
      t3_object *blk = t3_group_new();
      if (b % 2) { blk->position = t3_v3(rf(), rf(), rf()); t3_object_set_rotation(blk, rf(), rf(), rf()); }
      t3_object_add(dist, blk);
      for (int k = 0; k < 10; k++) {
        t3_object *m = t3_object_new();
        m->position = t3_v3(rf() * 5, rf() * 5, rf() * 5);
        m->scale = t3_v3(1 + rf() * 0.5f, 1, 1);
        if (k == 3) { m->matrix_auto_update = false; t3_mat4_compose(&m->matrix, m->position, m->quaternion, m->scale); }
        t3_object_add(blk, m);
        t3_release(m);
      }
      t3_release(blk);
    }
    t3_release(dist);
  }
  all = malloc(40000 * sizeof *all);
  int frames_bad = 0;
  for (int frame = 0; frame < 60; frame++) {
    nall = 0;
    collect(&s->base);
    /* moves */
    for (int k = 0; k < 50; k++) {
      t3_object *o = all[1 + rnd() % (nall - 1)];
      switch (rnd() % 6) {
      case 0: o->position.x += rf(); break;
      case 1: t3_object_set_rotation(o, rf(), rf(), rf()); break;
      case 2: o->scale.y = 1 + rf() * 0.3f; break;
      case 3: if (!o->matrix_auto_update) { o->matrix.e[12] += 1; o->matrix_world_needs_update = true; } break;
      case 4: if (!o->child_count) { t3_mat4 m; t3_mat4_compose(&m, t3_v3(rf(), rf(), rf()), t3_quat_identity(), t3_v3(1, 1, 1)); t3_object_set_matrix_world(o, &m); } break;
      default: o->matrix_auto_update = !o->matrix_auto_update; if (!o->matrix_auto_update) o->matrix_world_needs_update = true; break;
      }
    }
    /* graph changes on some frames */
    if (frame % 10 == 5) {
      t3_object *o = t3_object_new();
      o->position = t3_v3(rf(), rf(), rf());
      t3_object_add(all[1 + rnd() % (nall - 1)], o);
      t3_release(o);
      t3_object *v = all[1 + rnd() % (nall - 1)];
      if (v->parent && !v->child_count) t3_object_remove(v->parent, v);
    }
    /* a reshaping onUpdateMatrixWorld in the middle of the walk */
    t3_object *cbo = NULL;
    if (frame == 30) {
      cbo = s->base.children[20]->children[30];
      cbo->on_update_matrix_world = reshape;
      cb_reshape = 1;
      cb_calls = 0;
    }
    if (frame == 31) { cb_calls = 0; }
    t3_object_update_matrix_world(s, false);
    if (frame == 30) check(cb_calls == 1, "onUpdateMatrixWorld ran once in the walk that reshaped the graph");
    if (frame == 31) check(cb_calls == 1, "onUpdateMatrixWorld ran once in the next walk");
    if (control && frame == 40) for (int k = 0; k < 20; k++) all[1 + k * 97]->position.z += 3;
    reference(&s->base, NULL);
    int n = 0, bad = compare(&s->base, &n);
    if (bad) { frames_bad++; if (frames_bad < 4) printf("test_world_walk: frame %d: %d of %d world matrices differ\n", frame, bad, n); }
  }
  check(frames_bad == 0, "every world matrix matches the reference on every frame");

  /* a forced update recomputes nothing that cannot have changed and keeps the matrices */
  uint32_t rc = t3_world_recompute_count();
  t3_object_update_matrix_world(s, true);
  t3_object_update_matrix_world(s, true);
  reference(&s->base, NULL);
  { int n = 0; check(compare(&s->base, &n) == 0, "forced updates keep the matrices"); }
  uint32_t rc2 = t3_world_recompute_count();
  t3_object_update_matrix_world(s, false);
  check(t3_world_recompute_count() == rc2, "a still graph recomputes no world matrix");
  (void)rc;

  /* the cost of walking a still graph (every object visited, nothing recomputed) */
  nall = 0;
  collect(&s->base);
  /* the fastest of 40 batches of 10 walks (a loaded machine slows some) */
  double ns = 1e30;
  for (int batch = 0; batch < 40; batch++) {
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < 10; i++) t3_object_update_matrix_world(s, false);
    clock_gettime(CLOCK_MONOTONIC, &b);
    double t = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / 10;
    if (t < ns) ns = t;
  }
  printf("test_world_walk: a still walk of %d objects: %.0f us (%.1f ns an object)\n", nall, ns / 1000, ns / nall);
  /* and from cold caches, as in a game frame whose other work came between two walks */
  {
    size_t big = 64u << 20;
    volatile unsigned char *junk = malloc(big);
    double cold = 1e30;
    for (int batch = 0; batch < 12; batch++) {
      for (size_t k = 0; k < big; k += 64) junk[k] += 1;
      struct timespec a, b;
      clock_gettime(CLOCK_MONOTONIC, &a);
      t3_object_update_matrix_world(s, false);
      clock_gettime(CLOCK_MONOTONIC, &b);
      double t = (b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec);
      if (t < cold) cold = t;
    }
    free((void *)junk);
    printf("test_world_walk: the same walk from cold caches: %.0f us (%.1f ns an object)\n", cold / 1000, cold / nall);
  }

  t3_release(s);
  free(all);
  if (!fails) puts("test_world_walk: ok");
  return fails ? 1 : 0;
}
