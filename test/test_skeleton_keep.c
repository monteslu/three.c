/* A render keeps a skeleton's bone matrices when no world matrix changed since its last update (the prepass, colour
 * and transparent renders of one frame update it once), and updates them after any bone moves, by its position, by
 * t3_object_set_matrix_world or by its parent, in the colour render and in a depth pass:
 *  - two renders with nothing moved: the second leaves bone_matrices (and the version) alone;
 *  - a bone moved between them: its matrix in bone_matrices is the new world x inverse, bit for bit;
 *  - a world matrix set through t3_object_set_matrix_world, a parent moved, a depth pass first: the same;
 *  - another object moving (not a bone): by row (the default) every row kept, the version too; with
 *    T3_TEST_SKELETON_KEEP=1 (0.187.65's rule) updated again (the key is any world change), with the same bytes;
 *  - one bone of three moved, by row: that row alone computed again (t3__skeleton_rows), the bytes right.
 * The controls (T3_TEST_SKELETON_KEEP=2: kept even after a world change; =4: a row kept while its bone is the same
 * object) must fail. GLES (EGL surfaceless). */
#include <EGL/egl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "three.h"

void t3__skeleton_rows(unsigned out[2]);

static int fails;
static void check(int ok, const char *what) {
  if (!ok) { printf("test_skeleton_keep: FAIL %s\n", what); fails++; }
}
/* bone i's matrix as three.js computes it (Skeleton.update): matrixWorld x boneInverse */
static int bone_ok(const t3_skeleton *sk, int i) {
  t3_mat4 m;
  t3_mat4_multiply(&m, &sk->bones[i]->matrix_world, &sk->bone_inverses[i]);
  return !memcmp(m.e, sk->bone_matrices + i * 16, sizeof m.e);
}
static int all_ok(const t3_skeleton *sk) {
  for (int i = 0; i < sk->bone_count; i++) if (!bone_ok(sk, i)) return 0;
  return 1;
}

int main(void) {
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, 32, EGL_HEIGHT, 32, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) return fprintf(stderr, "no context\n"), 2;

  t3_renderer *r = t3_renderer_new(32, 32);
  t3_scene *s = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(50, 1, 0.1f, 100);
  t3_object_set_position(cam, 0, 0, 10);
  t3_object_look_at(cam, 0, 0, 0);
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);
  t3_object *b[3];
  for (int i = 0; i < 3; i++) b[i] = t3_bone_new();
  t3_object_add(b[0], b[1]);
  t3_object_add(b[1], b[2]);
  t3_object_set_position(b[1], 0, 1, 0);
  t3_object_set_position(b[2], 0, 1, 0);
  t3_skinned_mesh *sm = t3_skinned_mesh_new(g, m);
  t3_object_add(&s->base, sm);
  t3_object_add(&sm->mesh.base, b[0]);
  t3_object_update_matrix_world(s, true);
  t3_skeleton *sk = t3_skeleton_new(b, 3, NULL);
  t3_skinned_mesh_bind(sm, sk, NULL);
  t3_mesh *other = t3_mesh_new(g, m);
  t3_object_add(&s->base, other);

  t3_renderer_render_depth(r, s, cam);
  check(all_ok(sk), "a depth pass first: every bone updated");
  t3_renderer_render(r, s, cam);
  check(all_ok(sk), "the first render: every bone right");
  uint32_t v = sk->version;
  t3_renderer_render(r, s, cam);
  check(sk->version == v, "a second render with nothing moved keeps the bone matrices");
  check(all_ok(sk), "and they are right");
  t3_object_set_position(b[2], 0.5f, 1, 0);
  t3_renderer_render(r, s, cam);
  check(sk->version != v && all_ok(sk), "a bone moved: updated");
  t3_mat4 w;
  t3_mat4_identity(&w);
  w.e[12] = 2; w.e[13] = 3;
  t3_object_set_matrix_world(b[1], &w);
  t3_renderer_render(r, s, cam);
  check(all_ok(sk), "a bone's world matrix set: updated");
  t3_object_set_position(sm, 1, 0, 0);   /* the parent of the bones */
  t3_renderer_render(r, s, cam);
  check(all_ok(sk), "the skinned mesh (the bones' parent) moved: updated");
  v = sk->version;
  t3_object_set_position(other, 3, 0, 0);
  t3_renderer_render(r, s, cam);
  const char *km = getenv("T3_TEST_SKELETON_KEEP");
  int mode = km ? atoi(km) : 3;
  if (mode == 1) check(sk->version != v && all_ok(sk), "another object moved: updated again, the same bytes");
  else if (mode == 3) check(sk->version == v && all_ok(sk), "another object moved: every row kept, the bytes right");
  unsigned r0[2], r1[2];
  t3__skeleton_rows(r0);
  t3_object_set_position(b[2], 0.25f, 1, 0);   /* the last bone alone */
  t3_renderer_render(r, s, cam);
  t3__skeleton_rows(r1);
  check(all_ok(sk), "the last bone moved: its row right");
  if (mode == 3) check(r1[0] - r0[0] == 1 && r1[1] - r0[1] == 2, "the last bone moved: that row alone computed again");
  t3_object_set_position(b[0], 0, -1, 0);
  t3_renderer_render(r, s, cam);
  check(all_ok(sk), "the root bone moved: updated");
  v = sk->version;
  t3_renderer_render(r, s, cam);
  check(sk->version == v && all_ok(sk), "the next render keeps them");

  for (int i = 0; i < 3; i++) t3_release(b[i]);
  t3_release(sm); t3_release(sk); t3_release(other);
  t3_release(g); t3_release(m); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_skeleton_keep: ok");
  return fails ? 1 : 0;
}
