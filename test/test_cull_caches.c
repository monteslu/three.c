/* The renderer's per-scene caches follow the scene as the plain walks did:
 *  - an InstancedMesh is culled by its instances' sphere, which follows an
 *    instance matrix change once instance_matrix->version moves, a count
 *    change and t3_instanced_mesh_set_bounding_sphere, frame after frame
 *    with nothing else in the scene changing (the culling arrays keep the
 *    spheres of unchanged meshes);
 *  - a depth pass (t3_renderer_render_depth) draws the visible casters in its
 *    camera's frustum (batched over the culling arrays): not one whose parent
 *    is hidden, not one outside, one moved into view the next pass;
 *  - the same for meshes deep in a list of 600 instanced meshes (tested in chunks), and for one moved while hidden
 *    (its sphere is checked once it is shown);
 *  - meshes moved into and out of view by their position and by t3_object_set_matrix_world are culled again (the
 *    renderer refreshes the spheres of the entries noted as moved), and so are moves past what the notes hold;
 *  - a depth pass updates the skeleton of every skinned mesh in the scene.
 * The control (T3_TEST_CONTROL=1) expects the culled mesh to stay culled after
 * its instance moved back into view and must fail. GLES (EGL surfaceless). */
#include <EGL/egl.h>
#include <stdio.h>
#include <stdlib.h>

#include "three.h"

#define W 64
#define H 64

static int fails;
static void check(int ok, const char *what) {
  if (!ok) { printf("test_cull_caches: FAIL %s\n", what); fails++; }
}

static void place(t3_instanced_mesh *im, int i, float x, float y, float z) {
  t3_mat4 m;
  t3_mat4_identity(&m);
  m.e[12] = x; m.e[13] = y; m.e[14] = z;
  t3_instanced_mesh_set_matrix_at(im, i, &m);
}

/* the scene's draws in a render (less the render's own, the output pass: measured with nothing in view) */
static unsigned base_calls;
static unsigned draws(t3_renderer *r, t3_scene *s, t3_camera *cam) {
  t3_renderer_render(r, s, cam);
  return t3_renderer_info(r)->calls - base_calls;
}
static unsigned depth_draws(t3_renderer *r, t3_scene *s, t3_camera *cam) {
  unsigned before = t3_renderer_info(r)->calls;
  t3_renderer_render_depth(r, s, cam);
  return t3_renderer_info(r)->calls - before;
}

int main(void) {
  int control = getenv("T3_TEST_CONTROL") != NULL;
  EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!eglInitialize(d, NULL, NULL)) return fprintf(stderr, "eglInitialize failed\n"), 2;
  EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE };
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, ca, &cfg, 1, &n) || !n) return fprintf(stderr, "no config\n"), 2;
  EGLint sa[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
  EGLSurface surf = eglCreatePbufferSurface(d, cfg, sa);
  eglBindAPI(EGL_OPENGL_ES_API);
  EGLint xa[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
  EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, xa);
  if (!ctx || !eglMakeCurrent(d, surf, surf, ctx)) return fprintf(stderr, "no context\n"), 2;

  t3_renderer *r = t3_renderer_new(W, H);
  t3_scene *s = t3_scene_new();
  t3_camera *cam = t3_perspective_camera_new(50, 1, 0.1f, 100);
  t3_object_set_position(cam, 0, 0, 10);
  t3_object_look_at(cam, 0, 0, 0);
  t3_geometry *g = t3_box_geometry_new(1, 1, 1, 1, 1, 1);
  t3_material *m = t3_mesh_basic_material_new(0xffffff);

  /* many still meshes beside it, so the culling arrays are the batched path's */
  t3_object *field = t3_group_new();
  t3_object_add(&s->base, field);
  for (int i = 0; i < 200; i++) {
    t3_mesh *b = t3_mesh_new(g, m);
    t3_object_set_position(b, 1000 + i, 0, 0);   /* out of view */
    t3_object_add(field, b);
    t3_release(b);
  }
  t3_renderer_render(r, s, cam);
  base_calls = t3_renderer_info(r)->calls;
  t3_instanced_mesh *im = t3_instanced_mesh_new(g, m, 1);
  place(im, 0, 0, 0, 0);
  t3_object_add(&s->base, im);
  check(draws(r, s, cam) == 1, "the instanced mesh in view draws");
  check(draws(r, s, cam) == 1, "and again, nothing changed");
  place(im, 0, 500, 0, 0);
  im->instance_matrix->version++;
  check(draws(r, s, cam) == 0, "its instance moved out of view (version bumped): culled");
  check(draws(r, s, cam) == 0, "still culled the next frame");
  place(im, 0, 0, 0, 0);
  im->instance_matrix->version++;
  unsigned back = draws(r, s, cam);
  if (control) check(back == 0, "control: culled after moving back into view");
  else check(back == 1, "moved back into view (version bumped): drawn");
  /* the count: two instances, the second in view while the first is out of it */
  t3_instanced_mesh *im2 = t3_instanced_mesh_new(g, m, 2);
  place(im2, 0, 500, 0, 0);
  place(im2, 1, 0, 2, 0);
  im2->count = 1;
  t3_object_add(&s->base, im2);
  check(draws(r, s, cam) == 1, "a mesh whose only counted instance is out of view: culled");
  im2->count = 2;
  check(draws(r, s, cam) == 2, "its count raised to take in the instance in view: drawn");
  /* a fixed bounding sphere set out of view culls it, cleared it is computed again */
  t3_sphere far = { t3_v3(500, 0, 0), 1 };
  t3_instanced_mesh_set_bounding_sphere(im2, &far);
  check(draws(r, s, cam) == 1, "a bounding sphere set out of view culls it");
  t3_instanced_mesh_set_bounding_sphere(im2, NULL);
  check(draws(r, s, cam) == 2, "the bounding sphere cleared: computed from the instances again");
  t3_object_remove(&s->base, im2);
  t3_release(im2);

  /* many instanced meshes (the renderer tests them in chunks of 256): ones far into the list follow their moves too */
  t3_object *grove = t3_group_new();
  t3_object_add(&s->base, grove);
  t3_instanced_mesh *many[600];
  for (int i = 0; i < 600; i++) {
    many[i] = t3_instanced_mesh_new(g, m, 2);
    place(many[i], 0, 1000 + i, 0, 0);
    place(many[i], 1, i == 599 ? 2 : 1000 + i, i == 599 ? -2 : 5, 0);   /* (the last one's second instance in view) */
    many[i]->count = 1;
    t3_object_add(grove, many[i]);
  }
  check(draws(r, s, cam) == 1, "600 more instanced meshes, all out of view: only the first one draws");
  place(many[300], 0, -2, 0, 0); many[300]->instance_matrix->version++;
  many[599]->count = 2;
  check(draws(r, s, cam) == 3, "one in the second chunk moved into view, the last one's count raised to its instance in view: drawn");
  place(many[300], 0, 900, 0, 0); many[300]->instance_matrix->version++;
  check(draws(r, s, cam) == 2, "the one in the second chunk moved out again: culled");
  many[599]->count = 1;
  check(draws(r, s, cam) == 1, "the last one's count dropped back: culled");
  /* one moved into view while hidden (its sphere is not checked while hidden), then shown: drawn; moved out while
   * hidden, then shown: culled */
  many[100]->mesh.base.visible = false;
  check(draws(r, s, cam) == 1, "a hidden one: not drawn");
  place(many[100], 0, 1, 1, 0); many[100]->instance_matrix->version++;
  check(draws(r, s, cam) == 1, "moved into view while hidden: still not drawn");
  many[100]->mesh.base.visible = true;
  check(draws(r, s, cam) == 2, "shown again after moving into view while hidden: drawn");
  many[100]->mesh.base.visible = false;
  draws(r, s, cam);
  place(many[100], 0, 800, 0, 0); many[100]->instance_matrix->version++;
  draws(r, s, cam);
  many[100]->mesh.base.visible = true;
  check(draws(r, s, cam) == 1, "shown again after moving out of view while hidden: culled");
  t3_object_remove(&s->base, grove);
  for (int i = 0; i < 600; i++) t3_release(many[i]);
  t3_release(grove);

  /* moves noted as world matrices are recomputed: a still mesh among many moved into view by its position (the
   * render's world update), another by t3_object_set_matrix_world, back out again; and more moves in one frame than
   * the notes hold (every entry checked) */
  {
    unsigned before = draws(r, s, cam);
    t3_object *a = field->children[150], *b = field->children[151];
    t3_object_set_position(a, 0, -2, 0);
    check(draws(r, s, cam) == before + 1, "a still mesh moved into view by its position: drawn");
    t3_object_set_position(a, 1150, 0, 0);
    check(draws(r, s, cam) == before, "moved out again: culled");
    t3_mat4 wm;
    t3_mat4_identity(&wm);
    wm.e[12] = 2; wm.e[13] = -2;
    t3_object_set_matrix_world(b, &wm);
    check(draws(r, s, cam) == before + 1, "another moved into view by its world matrix: drawn");
    wm.e[12] = 1151; wm.e[13] = 0;
    t3_object_set_matrix_world(b, &wm);
    check(draws(r, s, cam) == before, "moved out again: culled");
    t3_object *crowd = t3_group_new();
    t3_object_add(&s->base, crowd);
    for (int i = 0; i < 9000; i++) {
      t3_mesh *c = t3_mesh_new(g, m);
      t3_object_set_position(c, 2000 + (i % 100), 0, (float)(i / 100));
      t3_object_add(crowd, c);
      t3_release(c);
    }
    check(draws(r, s, cam) == before, "9000 more meshes out of view: none drawn");
    for (int i = 0; i < 9000; i++) crowd->children[i]->position.y += 1;
    crowd->children[8999]->position = t3_v3(0, 2, 0);
    check(draws(r, s, cam) == before + 1, "9000 moved in one frame (more than the notes hold), one into view: drawn");
    t3_object_remove(&s->base, crowd);
    t3_release(crowd);
  }

  /* depth passes: casters, culled by the pass camera's frustum */
  im->mesh.base.cast_shadow = true;
  t3_object *hidden = t3_group_new();
  hidden->visible = false;
  t3_object_add(&s->base, hidden);
  t3_material *m2 = t3_mesh_basic_material_new(0xff0000);   /* (its own material: not auto-instanced with the other) */
  t3_mesh *under = t3_mesh_new(g, m2);
  under->base.cast_shadow = true;
  t3_object_add(hidden, under);
  t3_mesh *out = t3_mesh_new(g, m);
  out->base.cast_shadow = true;
  t3_object_set_position(out, -400, 0, 0);
  t3_object_add(&s->base, out);
  check(depth_draws(r, s, cam) == 1, "a depth pass draws the one caster in view (not the hidden one, not the far one)");
  t3_object_set_position(out, 1, 0, 0);
  check(depth_draws(r, s, cam) == 2, "the far caster moved into view: drawn by the next depth pass");
  hidden->visible = true;
  check(depth_draws(r, s, cam) == 3, "its hidden parent shown: drawn");

  /* a depth pass updates a skinned mesh's skeleton */
  t3_object *bone = t3_object_new();
  t3_skeleton *sk = t3_skeleton_new(&bone, 1, NULL);
  t3_skinned_mesh *sm = t3_skinned_mesh_new(g, m);
  t3_skinned_mesh_bind(sm, sk, NULL);
  t3_object_add(field, sm);
  t3_object_add(&sm->mesh.base, bone);
  unsigned f0 = sk->frame;
  t3_renderer_render_depth(r, s, cam);
  check(sk->frame != f0, "a depth pass updated the skinned mesh's skeleton");

  t3_release(bone); t3_release(sm); t3_release(sk);
  t3_release(under); t3_release(out); t3_release(hidden);
  t3_release(im); t3_release(field);
  t3_release(g); t3_release(m); t3_release(m2); t3_release(cam); t3_release(s);
  t3_renderer_destroy(r);
  if (!fails) puts("test_cull_caches: ok");
  return fails ? 1 : 0;
}
